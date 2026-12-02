#include "bridge.h"

#include <gst/app/gstappsink.h>
#include <gst/gst.h>
#include <gst/sdp/sdp.h>
#include <gst/video/video.h>
#include <gst/webrtc/webrtc.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_PENDING = 128, MAX_DEVICES = 32, MAX_ICE_SERVERS = 9 };
enum { WORK_RECEIVE = 100, WORK_REMOTE_READY, WORK_CONTROL };
enum { DEVICE_INPUT, DEVICE_OUTPUT, DEVICE_CAMERA };

typedef struct Packet {
    int kind;
    int value;
    int mline;
    char *payload;
    GstPad *pad;
    gulong block;
} Packet;

typedef struct Device {
    GstDevice *object;
    char *name;
} Device;

struct TcCall {
    gatomicrefcount refs;
    GMutex lock;
    GCond wake;
    gboolean caller;
    gboolean testing;
    gboolean started;
    gboolean closing;
    gboolean held;
    gboolean muted;
    gboolean camera_on;
    gboolean sends_video;
    gboolean remote_video;
    gboolean ready;
    gboolean local_published;
    gboolean local_end_pending;
    gboolean local_end_published;
    gboolean offer_requested;
    gboolean remote_requested;
    gboolean remote_ready;
    int error;
    int output;
    int camera;
    unsigned pending_signals;
    char *stun;
    GPtrArray *turn;
    GQueue events;
    GQueue early_local;
    GQueue early_remote;
    GQueue work;
    GPtrArray *inputs;
    GPtrArray *outputs;
    GPtrArray *cameras;
    GstDeviceMonitor *monitor;
    GstElement *pipeline;
    GstElement *peer;
    GstElement *audio_source;
    GstElement *audio_mute;
    GstElement *audio_playback_volume;
    GstElement *audio_sink;
    GstElement *camera_source;
    GstAppSink *frames;
#ifdef TEYRA_CALL_MEDIA_TEST
    gint audio_tone_buffers;
    gint audio_quiet_buffers;
#endif
};

static gsize gst_available;
#ifdef TEYRA_CALL_MEDIA_TEST
static gint running_tests;
#endif

static gboolean factory(const char *name) {
    GstElementFactory *element = gst_element_factory_find(name);
    if (!element) return FALSE;
    gst_object_unref(element);
    return TRUE;
}

static const char *os_device(int kind) {
#ifdef __APPLE__
    const char *names[] = {"osxaudiosrc", "osxaudiosink", "avfvideosrc"};
    return factory(names[kind]) ? names[kind] : NULL;
#elif defined(_WIN32)
    const char *names[] = {"wasapi2src", "wasapi2sink", "mfvideosrc"};
    const char *compat[] = {"wasapisrc", "wasapisink", "ksvideosrc"};
    if (factory(names[kind])) return names[kind];
    return factory(compat[kind]) ? compat[kind] : NULL;
#else
    const char *pulse[] = {"pulsesrc", "pulsesink", "v4l2src"};
    const char *alsa[] = {"alsasrc", "alsasink", "pipewiresrc"};
    if (factory(pulse[kind])) return pulse[kind];
    return factory(alsa[kind]) ? alsa[kind] : NULL;
#endif
}

static gboolean initialize(void) {
    if (g_once_init_enter(&gst_available)) {
        gboolean ok = gst_init_check(NULL, NULL, NULL);
        g_once_init_leave(&gst_available, ok ? 1 : 2);
    }
    return gst_available == 1;
}

static gboolean can_audio(void) {
    const char *required[] = {
        "webrtcbin", "nicesrc", "nicesink", "dtlssrtpenc", "dtlssrtpdec",
        "opusenc", "opusdec", "rtpopuspay", "rtpopusdepay", "queue",
        "audioconvert", "audioresample", "volume", "capsfilter"
    };
    if (!initialize()) return FALSE;
    for (guint index = 0; index < G_N_ELEMENTS(required); index++) {
        if (!factory(required[index])) return FALSE;
    }
    return TRUE;
}

static gboolean can_video(void) {
    return factory("videotestsrc") && factory("vp8enc") && factory("vp8dec")
        && factory("rtpvp8pay") && factory("rtpvp8depay") && factory("videoconvert")
        && factory("videoscale") && factory("videorate") && factory("appsink");
}

int teyra_dc_abi(void) { return TC_ABI; }

int teyra_dc_capabilities(void) {
    if (!can_audio() || !os_device(DEVICE_INPUT) || !os_device(DEVICE_OUTPUT)) return 0;
    int mask = TC_AUDIO | TC_OUTPUTS;
    if (can_video()) mask |= TC_VIDEO;
    return mask;
}

static Packet *packet(int kind, int mline, const char *payload) {
    Packet *value = g_new0(Packet, 1);
    value->kind = kind;
    value->mline = mline;
    value->payload = g_strdup(payload);
    return value;
}

static void free_packet(gpointer raw) {
    Packet *value = raw;
    if (value->pad) {
        if (value->block) gst_pad_remove_probe(value->pad, value->block);
        gst_object_unref(value->pad);
    }
    g_free(value->payload);
    g_free(value);
}

static void free_device(gpointer raw) {
    Device *device = raw;
    gst_clear_object(&device->object);
    g_free(device->name);
    g_free(device);
}

static TcCall *call_ref(TcCall *call) {
    g_atomic_ref_count_inc(&call->refs);
    return call;
}

static void call_unref(gpointer raw) {
    TcCall *call = raw;
    if (!g_atomic_ref_count_dec(&call->refs)) return;
    g_queue_clear_full(&call->events, free_packet);
    g_queue_clear_full(&call->early_local, free_packet);
    g_queue_clear_full(&call->early_remote, free_packet);
    g_queue_clear_full(&call->work, free_packet);
    g_ptr_array_unref(call->turn);
    g_ptr_array_unref(call->inputs);
    g_ptr_array_unref(call->outputs);
    g_ptr_array_unref(call->cameras);
    g_free(call->stun);
    g_cond_clear(&call->wake);
    g_mutex_clear(&call->lock);
    g_free(call);
}

static void release_signal(gpointer raw, GClosure *closure) {
    (void)closure;
    call_unref(raw);
}

static void failed_locked(TcCall *call, int error) {
    if (call->closing || call->error) return;
    call->error = error;
    call->ready = FALSE;
    if (call->events.length >= MAX_PENDING) g_queue_clear_full(&call->events, free_packet);
    g_queue_push_tail(&call->events, packet(TC_FAILED, 0, NULL));
    g_cond_signal(&call->wake);
}

static void failed(TcCall *call, int error) {
    g_mutex_lock(&call->lock);
    failed_locked(call, error);
    g_mutex_unlock(&call->lock);
}

static void event_locked(TcCall *call, Packet *value) {
    if (call->closing || call->error) {
        free_packet(value);
        return;
    }
    if (call->events.length >= MAX_PENDING) {
        free_packet(value);
        failed_locked(call, TC_ERR_CAPACITY);
        return;
    }
    g_queue_push_tail(&call->events, value);
}

static gboolean work(TcCall *call, Packet *value) {
    gboolean accepted = FALSE;
    g_mutex_lock(&call->lock);
    if (call->started && !call->closing && !call->error
        && call->work.length + call->pending_signals < MAX_PENDING) {
        g_queue_push_tail(&call->work, value);
        g_cond_signal(&call->wake);
        accepted = TRUE;
    }
    g_mutex_unlock(&call->lock);
    if (!accepted) free_packet(value);
    return accepted;
}

static GstElement *peer_ref(TcCall *call) {
    g_mutex_lock(&call->lock);
    GstElement *peer = !call->closing && !call->error && call->peer ? gst_object_ref(call->peer) : NULL;
    g_mutex_unlock(&call->lock);
    return peer;
}

static TcCall *create_call(gboolean caller, gboolean testing) {
    if (!can_audio() || (!testing && !teyra_dc_capabilities())) return NULL;
    TcCall *call = g_new0(TcCall, 1);
    g_atomic_ref_count_init(&call->refs);
    g_mutex_init(&call->lock);
    g_cond_init(&call->wake);
    call->caller = caller;
    call->testing = testing;
    call->turn = g_ptr_array_new_with_free_func(g_free);
    call->inputs = g_ptr_array_new_with_free_func(free_device);
    call->outputs = g_ptr_array_new_with_free_func(free_device);
    call->cameras = g_ptr_array_new_with_free_func(free_device);
    return call;
}

TcCall *teyra_dc_create(int caller) { return create_call(caller != 0, FALSE); }

#ifdef TEYRA_CALL_MEDIA_TEST
TcCall *teyra_dc_test_create(int caller) { return create_call(caller != 0, TRUE); }
unsigned teyra_dc_test_audio_buffers(TcCall *call, int quiet) {
    return (unsigned)g_atomic_int_get(quiet ? &call->audio_quiet_buffers : &call->audio_tone_buffers);
}

int teyra_dc_test_wait_closed(void) {
    const gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (g_atomic_int_get(&running_tests) && g_get_monotonic_time() < end) g_usleep(10000);
    return g_atomic_int_get(&running_tests) == 0;
}
#endif

static gboolean text_within(const char *text, size_t maximum) {
    if (!text) return FALSE;
    size_t length = strlen(text);
    return length <= maximum && g_utf8_validate(text, (gssize)length, NULL);
}

int teyra_dc_add_ice(TcCall *call, const char *url, const char *user, const char *password) {
    if (!call || call->started || !text_within(url, 512)
        || !text_within(user, 2048) || !text_within(password, 2048)
        || (*user == '\0') != (*password == '\0')) return 0;
    const char *colon = strchr(url, ':');
    if (!colon) return 0;
    char *scheme = g_strndup(url, (gsize)(colon - url));
    const char *host = colon + 1;
    if (g_str_has_prefix(host, "//")) host += 2;
    if (!*host || strpbrk(host, "@/\\# \t\r\n")) {
        g_free(scheme);
        return 0;
    }
    gboolean turn = strcmp(scheme, "turn") == 0 || strcmp(scheme, "turns") == 0;
    gboolean stun = strcmp(scheme, "stun") == 0;
    if (!turn && !stun) {
        g_free(scheme);
        return 0;
    }
    gboolean accepted = TRUE;
    if (stun) {
        if (*user) accepted = FALSE;
        else if (!call->stun) call->stun = g_strdup_printf("stun://%s", host);
    } else if (call->turn->len >= MAX_ICE_SERVERS || !*user) {
        accepted = FALSE;
    } else {
        char *escaped_user = g_uri_escape_string(user, NULL, FALSE);
        char *escaped_password = g_uri_escape_string(password, NULL, FALSE);
        char *uri = g_strdup_printf("%s://%s:%s@%s", scheme, escaped_user, escaped_password, host);
        g_ptr_array_add(call->turn, uri);
        g_free(escaped_password);
        g_free(escaped_user);
    }
    g_free(scheme);
    return accepted;
}

static void connection_changed(GstElement *peer, GParamSpec *spec, TcCall *call) {
    (void)spec;
    GstWebRTCPeerConnectionState state;
    g_object_get(peer, "connection-state", &state, NULL);
    g_mutex_lock(&call->lock);
    if (state == GST_WEBRTC_PEER_CONNECTION_STATE_CONNECTED && !call->ready) {
        call->ready = TRUE;
        event_locked(call, packet(TC_READY, 0, NULL));
    } else if (state == GST_WEBRTC_PEER_CONNECTION_STATE_DISCONNECTED && call->ready) {
        call->ready = FALSE;
        event_locked(call, packet(TC_DISCONNECTED, 0, NULL));
    } else if (state == GST_WEBRTC_PEER_CONNECTION_STATE_FAILED || state == GST_WEBRTC_PEER_CONNECTION_STATE_CLOSED) {
        failed_locked(call, TC_ERR_TRANSPORT);
    }
    g_mutex_unlock(&call->lock);
}

static void own_candidate(GstElement *peer, guint mline, gchar *candidate, TcCall *call) {
    (void)peer;
    if (!candidate || !*candidate) return;
    const char *prefix = g_str_has_prefix(candidate, "a=") ? candidate + 2 : candidate;
    if (mline > 32 || !text_within(prefix, TC_ICE_MAX - 120)
        || !g_str_has_prefix(prefix, "candidate:")) {
        failed(call, TC_ERR_SIGNAL);
        return;
    }
    g_mutex_lock(&call->lock);
    if (call->local_published) {
        event_locked(call, packet(TC_CANDIDATE, (int)mline, prefix));
    } else if (call->early_local.length < MAX_PENDING) {
        if (!call->closing && !call->error)
            g_queue_push_tail(&call->early_local, packet(TC_CANDIDATE, (int)mline, prefix));
    } else {
        failed_locked(call, TC_ERR_CAPACITY);
    }
    g_mutex_unlock(&call->lock);
}

static void publish_end_locked(TcCall *call) {
    if (!call->local_end_published && call->local_published && call->local_end_pending) {
        call->local_end_published = TRUE;
        event_locked(call, packet(TC_END_CANDIDATES, 0, NULL));
    }
}

static void gathering_changed(GstElement *peer, GParamSpec *spec, TcCall *call) {
    (void)spec;
    GstWebRTCICEGatheringState state;
    g_object_get(peer, "ice-gathering-state", &state, NULL);
    if (state != GST_WEBRTC_ICE_GATHERING_STATE_COMPLETE) return;
    g_mutex_lock(&call->lock);
    call->local_end_pending = TRUE;
    publish_end_locked(call);
    g_mutex_unlock(&call->lock);
}

typedef struct LocalDescription {
    TcCall *call;
    int kind;
    char *sdp;
} LocalDescription;

static gboolean promise_ok(GstPromise *promise) {
    if (gst_promise_wait(promise) != GST_PROMISE_RESULT_REPLIED) return FALSE;
    const GstStructure *reply = gst_promise_get_reply(promise);
    return !reply || !gst_structure_has_field(reply, "error");
}

static void release_description(gpointer raw) {
    LocalDescription *description = raw;
    call_unref(description->call);
    g_free(description->sdp);
    g_free(description);
}

static void local_set(GstPromise *promise, gpointer raw) {
    LocalDescription *description = raw;
    TcCall *call = description->call;
    if (promise_ok(promise)) {
        g_mutex_lock(&call->lock);
        event_locked(call, packet(description->kind, 0, description->sdp));
        call->local_published = TRUE;
        while (!g_queue_is_empty(&call->early_local))
            event_locked(call, g_queue_pop_head(&call->early_local));
        publish_end_locked(call);
        g_mutex_unlock(&call->lock);
    } else {
        failed(call, TC_ERR_SIGNAL);
    }
    gst_promise_unref(promise);
}

static void local_created(GstPromise *promise, gpointer raw) {
    TcCall *call = raw;
    GstElement *peer = peer_ref(call);
    if (!peer) {
        gst_promise_unref(promise);
        return;
    }
    GstWebRTCSessionDescription *description = NULL;
    const gchar *name = call->caller ? "offer" : "answer";
    const GstStructure *reply = promise_ok(promise) ? gst_promise_get_reply(promise) : NULL;
    if (reply) gst_structure_get(reply, name, GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &description, NULL);
    if (!description) {
        failed(call, TC_ERR_SIGNAL);
    } else {
        char *sdp = gst_sdp_message_as_text(description->sdp);
        if (!text_within(sdp, TC_SDP_MAX)) {
            failed(call, TC_ERR_SIGNAL);
            g_free(sdp);
        } else {
            LocalDescription *box = g_new0(LocalDescription, 1);
            box->call = call_ref(call);
            box->kind = call->caller ? TC_OFFER : TC_ANSWER;
            box->sdp = sdp;
            GstPromise *result = gst_promise_new_with_change_func(local_set, box, release_description);
            g_signal_emit_by_name(peer, "set-local-description", description, result);
        }
        gst_webrtc_session_description_free(description);
    }
    gst_object_unref(peer);
    gst_promise_unref(promise);
}

static void create_description(TcCall *call, GstElement *peer) {
    GstPromise *result = gst_promise_new_with_change_func(local_created, call_ref(call), call_unref);
    g_signal_emit_by_name(peer, call->caller ? "create-offer" : "create-answer", NULL, result);
}

static void negotiation_needed(GstElement *peer, TcCall *call) {
    g_mutex_lock(&call->lock);
    gboolean begin = call->caller && !call->offer_requested && !call->closing && !call->error;
    if (begin) call->offer_requested = TRUE;
    g_mutex_unlock(&call->lock);
    if (begin) create_description(call, peer);
}

static void remote_set(GstPromise *promise, gpointer raw) {
    TcCall *call = raw;
    if (promise_ok(promise)) {
        if (!work(call, packet(WORK_REMOTE_READY, 0, NULL))) failed(call, TC_ERR_CAPACITY);
    } else {
        failed(call, TC_ERR_SIGNAL);
    }
    gst_promise_unref(promise);
}

static void record_devices(TcCall *call) {
    if (call->testing) return;
    call->monitor = gst_device_monitor_new();
    gst_device_monitor_add_filter(call->monitor, "Audio/Source", NULL);
    gst_device_monitor_add_filter(call->monitor, "Audio/Sink", NULL);
    gst_device_monitor_add_filter(call->monitor, "Video/Source", NULL);
    gst_device_monitor_start(call->monitor);
    GList *found = gst_device_monitor_get_devices(call->monitor);
    g_mutex_lock(&call->lock);
    for (GList *entry = found; entry; entry = entry->next) {
        GstDevice *device = entry->data;
        GPtrArray *target = NULL;
        if (gst_device_has_classes(device, "Audio/Source")) target = call->inputs;
        if (gst_device_has_classes(device, "Audio/Sink")) target = call->outputs;
        if (gst_device_has_classes(device, "Video/Source")) target = call->cameras;
        if (target && target->len < MAX_DEVICES) {
            char *name = gst_device_get_display_name(device);
            if (!text_within(name, 511)) {
                g_free(name);
                continue;
            }
            Device *record = g_new0(Device, 1);
            record->object = gst_object_ref(device);
            record->name = name;
            g_ptr_array_add(target, record);
        }
    }
    g_mutex_unlock(&call->lock);
    g_list_free_full(found, gst_object_unref);
}

static GstElement *make_device(TcCall *call, int kind, int index) {
    if (call->testing) {
        const char *test[] = {"audiotestsrc", "fakesink", "videotestsrc"};
        GstElement *element = gst_element_factory_make(test[kind], NULL);
        if (element && kind != DEVICE_OUTPUT)
            g_object_set(element, "is-live", TRUE, NULL);
        return element;
    }
    GPtrArray *devices[] = {call->inputs, call->outputs, call->cameras};
    if (index > 0) {
        if ((guint)index > devices[kind]->len) return NULL;
        const Device *entry = g_ptr_array_index(devices[kind], (guint)index - 1);
        if (!entry->object) return NULL;
        return gst_device_create_element(entry->object, NULL);
    }
    const char *name = os_device(kind);
    return name ? gst_element_factory_make(name, NULL) : NULL;
}

static GstElement *black_video(void) {
    GstElement *source = gst_element_factory_make("videotestsrc", NULL);
    if (source) g_object_set(source, "is-live", TRUE, "pattern", 2, NULL);
    return source;
}

static int media_payload(const GstSDPMedia *media, const char *encoding) {
    size_t limit = strlen(encoding);
    for (guint index = 0; index < gst_sdp_media_attributes_len(media); index++) {
        const GstSDPAttribute *attribute = gst_sdp_media_get_attribute(media, index);
        if (!attribute->value || strcmp(attribute->key, "rtpmap") != 0) continue;
        char *end = NULL;
        long value = strtol(attribute->value, &end, 10);
        if (end == attribute->value || *end != ' ' || value < 0 || value > 127) continue;
        const char *name = end + 1;
        if (g_ascii_strncasecmp(name, encoding, limit) == 0 && name[limit] == '/')
            return (int)value;
    }
    return -1;
}

static gboolean add_send(TcCall *call, gboolean video, int payload) {
    GstElement *source = video ? black_video() : make_device(call, DEVICE_INPUT, 0);
    const char *audio =
        "queue max-size-buffers=12 leaky=downstream ! audioconvert ! audioresample ! "
        "audio/x-raw,rate=48000,channels=1 ! volume name=mute ! "
        "opusenc bitrate=32000 ! rtpopuspay pt=%d ! "
        "capsfilter caps=\"application/x-rtp,media=audio,encoding-name=OPUS,clock-rate=48000,payload=%d\"";
    const char *camera =
        "queue max-size-buffers=4 leaky=downstream ! videoconvert ! videoscale ! videorate ! "
        "video/x-raw,width=640,height=360,framerate=15/1 ! vp8enc deadline=1 cpu-used=8 "
        "keyframe-max-dist=30 target-bitrate=450000 ! rtpvp8pay pt=%d ! "
        "capsfilter caps=\"application/x-rtp,media=video,encoding-name=VP8,clock-rate=90000,payload=%d\"";
    char *description = g_strdup_printf(video ? camera : audio, payload, payload);
    GError *error = NULL;
    GstElement *chain = gst_parse_bin_from_description(description, TRUE, &error);
    g_free(description);
    if (!source || !chain || error) {
        gst_clear_object(&source);
        gst_clear_object(&chain);
        g_clear_error(&error);
        return FALSE;
    }
    gst_bin_add_many(GST_BIN(call->pipeline), source, chain, NULL);
    GstPad *send = gst_element_get_static_pad(chain, "src");
    GstPad *sink = gst_element_request_pad_simple(call->peer, video ? "sink_1" : "sink_0");
    gboolean linked = send && sink && gst_element_link(source, chain) && gst_pad_link(send, sink) == GST_PAD_LINK_OK;
    gst_clear_object(&send);
    gst_clear_object(&sink);
    if (!linked) return FALSE;

    if (video) {
        call->camera_source = source;
        g_mutex_lock(&call->lock);
        call->sends_video = TRUE;
        g_mutex_unlock(&call->lock);
    } else {
        call->audio_source = source;
        call->audio_mute = gst_bin_get_by_name(GST_BIN(chain), "mute");
        if (!call->audio_mute) return FALSE;
        g_object_set(call->audio_mute, "mute", call->muted || call->held, NULL);
    }
    gst_element_sync_state_with_parent(chain);
    gst_element_sync_state_with_parent(source);
    return TRUE;
}

static gboolean set_remote(TcCall *call, const Packet *value) {
    if (call->remote_requested || value->kind != (call->caller ? TC_ANSWER : TC_OFFER)) return FALSE;
    GstSDPMessage *sdp = NULL;
    if (gst_sdp_message_new(&sdp) != GST_SDP_OK) return FALSE;
    guint size = (guint)strlen(value->payload);
    GstSDPResult parsed = gst_sdp_message_parse_buffer((const guint8 *)value->payload, size, sdp);
    if (parsed != GST_SDP_OK || gst_sdp_message_medias_len(sdp) == 0 || gst_sdp_message_medias_len(sdp) > 8) {
        gst_sdp_message_free(sdp);
        return FALSE;
    }
    const GstSDPMedia *audio = gst_sdp_message_get_media(sdp, 0);
    const char *audio_kind = gst_sdp_media_get_media(audio);
    int audio_payload = media_payload(audio, "opus");
    if (g_strcmp0(audio_kind, "audio") != 0 || audio_payload < 0) {
        gst_sdp_message_free(sdp);
        return FALSE;
    }
    if (!call->caller) {
        if (!add_send(call, FALSE, audio_payload)) {
            gst_sdp_message_free(sdp);
            failed(call, TC_ERR_DEVICE);
            return FALSE;
        }
        if (gst_sdp_message_medias_len(sdp) > 1 && can_video()) {
            const GstSDPMedia *video = gst_sdp_message_get_media(sdp, 1);
            int video_payload = media_payload(video, "VP8");
            if (g_strcmp0(gst_sdp_media_get_media(video), "video") == 0 && video_payload >= 0
                && !add_send(call, TRUE, video_payload)) {
                gst_sdp_message_free(sdp);
                failed(call, TC_ERR_DEVICE);
                return FALSE;
            }
        }
    }
    call->remote_requested = TRUE;
    GstWebRTCSDPType type = call->caller ? GST_WEBRTC_SDP_TYPE_ANSWER : GST_WEBRTC_SDP_TYPE_OFFER;
    GstWebRTCSessionDescription *description = gst_webrtc_session_description_new(type, sdp);
    GstPromise *result = gst_promise_new_with_change_func(remote_set, call_ref(call), call_unref);
    g_signal_emit_by_name(call->peer, "set-remote-description", description, result);
    gst_webrtc_session_description_free(description);
    return TRUE;
}

static void remote_candidate(TcCall *call, const Packet *value) {
    if (value->kind == TC_END_CANDIDATES) {
        // The provider uses one ICE transport with MAX_BUNDLE.
        g_signal_emit_by_name(call->peer, "add-ice-candidate", 0u, NULL);
        return;
    }
    g_signal_emit_by_name(call->peer, "add-ice-candidate", (guint)value->mline, value->payload);
}

static GstPadProbeReturn block_for_link(GstPad *pad, GstPadProbeInfo *info, gpointer data) {
    (void)pad;
    (void)info;
    (void)data;
    return GST_PAD_PROBE_OK;
}

static void incoming_pad(GstElement *peer, GstPad *pad, TcCall *call) {
    (void)peer;
    if (gst_pad_get_direction(pad) != GST_PAD_SRC) return;
    Packet *request = packet(WORK_RECEIVE, 0, NULL);
    request->pad = gst_object_ref(pad);
    request->block = gst_pad_add_probe(pad, GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM, block_for_link, NULL, NULL);
    if (!work(call, request)) failed(call, TC_ERR_CAPACITY);
}

#ifdef TEYRA_CALL_MEDIA_TEST
static void test_audio(GstElement *sink, GstBuffer *buffer, GstPad *pad, TcCall *call) {
    (void)sink;
    (void)pad;
    GstMapInfo map = GST_MAP_INFO_INIT;
    if (!gst_buffer_map(buffer, &map, GST_MAP_READ)) return;
    gboolean tone = FALSE;
    for (gsize offset = 0; offset + 1 < map.size; offset += 2) {
        gint16 sample = (gint16)GST_READ_UINT16_LE(map.data + offset);
        if (sample > 200 || sample < -200) {
            tone = TRUE;
            break;
        }
    }
    if (map.size >= 2) {
        if (tone) g_atomic_int_inc(&call->audio_tone_buffers);
        else g_atomic_int_inc(&call->audio_quiet_buffers);
    }
    gst_buffer_unmap(buffer, &map);
}
#endif

static gboolean receive_media(TcCall *call, GstPad *pad) {
    GstCaps *caps = gst_pad_get_current_caps(pad);
    if (!caps) caps = gst_pad_query_caps(pad, NULL);
    if (!caps || !gst_caps_get_size(caps)) {
        gst_clear_caps(&caps);
        return FALSE;
    }
    const GstStructure *format = gst_caps_get_structure(caps, 0);
    const char *media = gst_structure_get_string(format, "media");
    const char *codec = gst_structure_get_string(format, "encoding-name");
    gboolean audio = g_strcmp0(media, "audio") == 0 && codec && g_ascii_strcasecmp(codec, "opus") == 0;
    gboolean video = g_strcmp0(media, "video") == 0 && codec && g_ascii_strcasecmp(codec, "VP8") == 0;
    gst_caps_unref(caps);
    if ((!audio && !video) || (audio && call->audio_sink) || (video && call->frames)) {
        GstElement *discard = gst_element_factory_make("fakesink", NULL);
        if (!discard) return FALSE;
        g_object_set(discard, "sync", FALSE, "async", FALSE, NULL);
        gst_bin_add(GST_BIN(call->pipeline), discard);
        GstPad *sinkpad = gst_element_get_static_pad(discard, "sink");
        gboolean linked = sinkpad && gst_pad_link(pad, sinkpad) == GST_PAD_LINK_OK;
        gst_clear_object(&sinkpad);
        return linked && gst_element_sync_state_with_parent(discard);
    }

    const char *audio_graph = call->testing
        ? "queue max-size-buffers=16 leaky=downstream ! rtpopusdepay ! opusdec ! audioconvert ! "
          "audioresample ! audio/x-raw,format=S16LE ! volume name=playback_volume"
        : "queue max-size-buffers=16 leaky=downstream ! rtpopusdepay ! opusdec ! audioconvert ! "
          "audioresample ! volume name=playback_volume";
    const char *video_graph =
        "queue max-size-buffers=6 leaky=downstream ! rtpvp8depay ! vp8dec ! videoconvert ! videoscale ! "
        "video/x-raw,format=RGBA,width=640,height=360 ! "
        "appsink name=frames sync=false async=false max-buffers=1 drop=true";
    GError *error = NULL;
    GstElement *chain = gst_parse_bin_from_description(audio ? audio_graph : video_graph, TRUE, &error);
    GstElement *sink = audio ? make_device(call, DEVICE_OUTPUT, call->output) : NULL;
    if (!chain || error || (audio && !sink)) {
        gst_clear_object(&chain);
        gst_clear_object(&sink);
        g_clear_error(&error);
        return FALSE;
    }
    gst_bin_add(GST_BIN(call->pipeline), chain);
    if (sink) {
        gst_bin_add(GST_BIN(call->pipeline), sink);
        if (!gst_element_link(chain, sink)) return FALSE;
        call->audio_sink = sink;
        call->audio_playback_volume = gst_bin_get_by_name(GST_BIN(chain), "playback_volume");
        if (!call->audio_playback_volume) return FALSE;
        g_object_set(call->audio_playback_volume, "mute", call->held, NULL);
#ifdef TEYRA_CALL_MEDIA_TEST
        if (call->testing) {
            g_object_set(sink, "signal-handoffs", TRUE, "sync", FALSE, "async", FALSE, NULL);
            g_signal_connect_data(sink, "handoff", G_CALLBACK(test_audio), call_ref(call), release_signal, 0);
        }
#endif
    }
    GstPad *sinkpad = gst_element_get_static_pad(chain, "sink");
    gboolean linked = sinkpad && gst_pad_link(pad, sinkpad) == GST_PAD_LINK_OK;
    gst_clear_object(&sinkpad);
    if (!linked || !gst_element_sync_state_with_parent(chain)
        || (sink && !gst_element_sync_state_with_parent(sink))) return FALSE;
    if (video) {
        GstElement *frames = gst_bin_get_by_name(GST_BIN(chain), "frames");
        if (!frames) return FALSE;
        g_mutex_lock(&call->lock);
        call->frames = GST_APP_SINK(frames);
        call->remote_video = TRUE;
        g_mutex_unlock(&call->lock);
    }
    return TRUE;
}

static gboolean replace_end(TcCall *call, GstElement **current, GstElement *replacement, gboolean source) {
    if (!replacement || !*current) {
        gst_clear_object(&replacement);
        return FALSE;
    }
    GstElement *old = *current;
    GstPad *pad = gst_element_get_static_pad(old, source ? "src" : "sink");
    GstPad *other = pad ? gst_pad_get_peer(pad) : NULL;
    gst_clear_object(&pad);
    if (!other) {
        gst_object_unref(replacement);
        return FALSE;
    }
    GstElement *neighbor = gst_pad_get_parent_element(other);
    gst_object_unref(other);
    if (!neighbor) {
        gst_object_unref(replacement);
        return FALSE;
    }

    GstState paused = GST_STATE_VOID_PENDING;
    if (gst_element_set_state(call->pipeline, GST_STATE_PAUSED) == GST_STATE_CHANGE_FAILURE
        || gst_element_get_state(call->pipeline, &paused, NULL, GST_SECOND) == GST_STATE_CHANGE_FAILURE
        || paused != GST_STATE_PAUSED) {
        gst_element_set_state(call->pipeline, GST_STATE_PLAYING);
        gst_object_unref(neighbor);
        gst_object_unref(replacement);
        return FALSE;
    }

    gst_element_set_state(old, GST_STATE_NULL);
    if (source) gst_element_unlink(old, neighbor);
    else gst_element_unlink(neighbor, old);
    gst_bin_add(GST_BIN(call->pipeline), replacement);
    gboolean linked = source ? gst_element_link(replacement, neighbor) : gst_element_link(neighbor, replacement);
    gboolean ready = linked && gst_element_sync_state_with_parent(replacement);
    if (ready) {
        gst_bin_remove(GST_BIN(call->pipeline), old);
        *current = replacement;
    } else {
        gst_element_set_state(replacement, GST_STATE_NULL);
        gst_bin_remove(GST_BIN(call->pipeline), replacement);
        gboolean restored = source ? gst_element_link(old, neighbor) : gst_element_link(neighbor, old);
        if (!restored || !gst_element_sync_state_with_parent(old)) failed(call, TC_ERR_DEVICE);
    }
    gst_object_unref(neighbor);
    if (gst_element_set_state(call->pipeline, GST_STATE_PLAYING) == GST_STATE_CHANGE_FAILURE)
        return FALSE;
    return ready;
}

static void worker_control(TcCall *call, const Packet *value) {
    if (value->mline == TC_MUTE || value->mline == TC_HOLD) {
        g_mutex_lock(&call->lock);
        if (value->mline == TC_MUTE) call->muted = value->value != 0;
        else call->held = value->value != 0;
        gboolean quiet = call->muted || call->held;
        g_mutex_unlock(&call->lock);
        if (call->audio_mute) g_object_set(call->audio_mute, "mute", quiet, NULL);
        if (call->audio_playback_volume) g_object_set(call->audio_playback_volume, "mute", call->held, NULL);
        return;
    }
    if (value->mline == TC_SELECT_OUTPUT) {
        int output = value->value;
        if (call->audio_sink && !replace_end(call, &call->audio_sink, make_device(call, DEVICE_OUTPUT, output), FALSE)) {
            failed(call, TC_ERR_DEVICE);
            return;
        }
        g_mutex_lock(&call->lock);
        call->output = output;
        g_mutex_unlock(&call->lock);
        return;
    }
    gboolean enabled = value->mline == TC_NEXT_CAMERA || value->value != 0;
    if (value->mline == TC_CAMERA && call->camera_on == enabled) return;
    int selected = call->camera;
    if (value->mline == TC_NEXT_CAMERA) {
        if (call->cameras->len < 2) return;
        selected = (selected % (int)call->cameras->len) + 1;
    }
    GstElement *source = enabled ? make_device(call, DEVICE_CAMERA, selected) : black_video();
    if (!replace_end(call, &call->camera_source, source, TRUE)) {
        failed(call, TC_ERR_DEVICE);
        return;
    }
    g_mutex_lock(&call->lock);
    call->camera = selected;
    call->camera_on = enabled;
    g_mutex_unlock(&call->lock);
}

static void drain_bus(TcCall *call, GstBus *bus) {
    GstMessage *message;
    while ((message = gst_bus_pop_filtered(bus, GST_MESSAGE_ERROR | GST_MESSAGE_EOS | GST_MESSAGE_LATENCY))) {
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_LATENCY) {
            gst_bin_recalculate_latency(GST_BIN(call->pipeline));
            gst_message_unref(message);
            continue;
        }
        int reason = TC_ERR_TRANSPORT;
        if (GST_MESSAGE_TYPE(message) == GST_MESSAGE_ERROR) {
            GError *error = NULL;
            gst_message_parse_error(message, &error, NULL);
            if (error && error->domain == GST_RESOURCE_ERROR) {
                reason = error->code == GST_RESOURCE_ERROR_NOT_AUTHORIZED ? TC_ERR_PERMISSION : TC_ERR_DEVICE;
            }
            g_clear_error(&error);
        }
        gst_message_unref(message);
        failed(call, reason);
    }
}

static void watch_devices(TcCall *call, GstBus *bus) {
    GstMessage *message;
    while (bus && (message = gst_bus_pop_filtered(bus, GST_MESSAGE_DEVICE_REMOVED))) {
        GstDevice *removed = NULL;
        gboolean lost = FALSE;
        gst_message_parse_device_removed(message, &removed);
        g_mutex_lock(&call->lock);
        GPtrArray *watched[] = {call->inputs, call->outputs, call->cameras};
        for (guint group = 0; group < G_N_ELEMENTS(watched); group++) {
            for (guint index = 0; index < watched[group]->len; index++) {
                Device *entry = g_ptr_array_index(watched[group], index);
                if (entry->object && entry->object == removed) {
                    gst_clear_object(&entry->object);
                    if (group == DEVICE_OUTPUT && call->output == (int)index + 1) lost = TRUE;
                    if (group == DEVICE_CAMERA && call->camera_on && call->camera == (int)index + 1) lost = TRUE;
                }
            }
        }
        if (lost) failed_locked(call, TC_ERR_DEVICE);
        g_mutex_unlock(&call->lock);
        gst_clear_object(&removed);
        gst_message_unref(message);
    }
}

static gboolean initialize_peer(TcCall *call) {
    GstElement *pipeline = gst_pipeline_new("teyra-call");
    GstElement *peer = gst_element_factory_make("webrtcbin", NULL);
    if (!pipeline || !peer) {
        gst_clear_object(&pipeline);
        gst_clear_object(&peer);
        return FALSE;
    }
    gst_bin_add(GST_BIN(pipeline), peer);
    call->pipeline = pipeline;
    g_mutex_lock(&call->lock);
    call->peer = peer;
    g_mutex_unlock(&call->lock);
    g_object_set(peer, "bundle-policy", GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE, NULL);
    if (call->stun) g_object_set(peer, "stun-server", call->stun, NULL);
    for (guint index = 0; index < call->turn->len; index++) {
        const char *uri = g_ptr_array_index(call->turn, index);
        gboolean accepted = FALSE;
        g_signal_emit_by_name(peer, "add-turn-server", uri, &accepted);
        if (!accepted) return FALSE;
    }

    g_signal_connect_data(peer, "on-negotiation-needed", G_CALLBACK(negotiation_needed), call_ref(call), release_signal, 0);
    g_signal_connect_data(peer, "on-ice-candidate", G_CALLBACK(own_candidate), call_ref(call), release_signal, 0);
    g_signal_connect_data(peer, "notify::ice-gathering-state", G_CALLBACK(gathering_changed), call_ref(call), release_signal, 0);
    g_signal_connect_data(peer, "notify::connection-state", G_CALLBACK(connection_changed), call_ref(call), release_signal, 0);
    g_signal_connect_data(peer, "pad-added", G_CALLBACK(incoming_pad), call_ref(call), release_signal, 0);

    record_devices(call);
    g_mutex_lock(&call->lock);
    gboolean stopping = call->closing;
    g_mutex_unlock(&call->lock);
    if (stopping) return FALSE;
    if (call->caller && (!add_send(call, FALSE, 111) || (can_video() && !add_send(call, TRUE, 96)))) return FALSE;
    return gst_element_set_state(pipeline, GST_STATE_PLAYING) != GST_STATE_CHANGE_FAILURE;
}

static void do_work(TcCall *call, Packet *value) {
    if (value->kind == WORK_RECEIVE) {
        if (!receive_media(call, value->pad)) failed(call, TC_ERR_DEVICE);
    } else if (value->kind == WORK_CONTROL) {
        worker_control(call, value);
    } else if (value->kind == WORK_REMOTE_READY) {
        call->remote_ready = TRUE;
        while (!g_queue_is_empty(&call->early_remote)) {
            Packet *candidate = g_queue_pop_head(&call->early_remote);
            remote_candidate(call, candidate);
            free_packet(candidate);
            g_mutex_lock(&call->lock);
            call->pending_signals--;
            g_mutex_unlock(&call->lock);
        }
        if (!call->caller) create_description(call, call->peer);
    } else if (value->kind == TC_CANDIDATE || value->kind == TC_END_CANDIDATES) {
        if (call->remote_ready) remote_candidate(call, value);
        else {
            g_queue_push_tail(&call->early_remote, packet(value->kind, value->mline, value->payload));
            g_mutex_lock(&call->lock);
            call->pending_signals++;
            g_mutex_unlock(&call->lock);
        }
    } else if (!set_remote(call, value)) {
        failed(call, TC_ERR_SIGNAL);
    }
}

static gpointer worker(gpointer raw) {
    TcCall *call = raw;
    gboolean initialized = initialize_peer(call);
    GstBus *bus = call->pipeline ? gst_element_get_bus(call->pipeline) : NULL;
    if (!initialized) {
        if (bus) drain_bus(call, bus);
        failed(call, TC_ERR_PROVIDER);
    }
    GstBus *monitor_bus = call->monitor ? gst_device_monitor_get_bus(call->monitor) : NULL;
    const gint64 deadline = g_get_monotonic_time() + 45 * G_TIME_SPAN_SECOND;
    gboolean connected = FALSE;
    gint64 disconnected_at = 0;
    for (;;) {
        if (bus) drain_bus(call, bus);
        watch_devices(call, monitor_bus);
        g_mutex_lock(&call->lock);
        const gint64 now = g_get_monotonic_time();
        if (call->ready) {
            connected = TRUE;
            disconnected_at = 0;
        } else if (connected && disconnected_at == 0) {
            disconnected_at = now;
        }
        if ((!connected && now >= deadline)
            || (disconnected_at != 0 && now - disconnected_at >= 15 * G_TIME_SPAN_SECOND)) {
            failed_locked(call, TC_ERR_TRANSPORT);
        }
        gboolean stop = call->closing || call->error;
        Packet *value = stop ? NULL : g_queue_pop_head(&call->work);
        if (!stop && !value)
            g_cond_wait_until(&call->wake, &call->lock, g_get_monotonic_time() + 20 * G_TIME_SPAN_MILLISECOND);
        g_mutex_unlock(&call->lock);
        if (stop) break;
        if (value) {
            do_work(call, value);
            free_packet(value);
        }
    }

    g_mutex_lock(&call->lock);
    GstElement *peer = call->peer;
    call->peer = NULL;
    GstAppSink *frames = call->frames;
    call->frames = NULL;
    call->camera_on = FALSE;
    call->remote_video = FALSE;
    GQueue pending = call->work;
    g_queue_init(&call->work);
    g_mutex_unlock(&call->lock);
    if (peer) g_signal_handlers_disconnect_by_data(peer, call);
    g_queue_clear_full(&pending, free_packet);
    if (call->pipeline) gst_element_set_state(call->pipeline, GST_STATE_NULL);
    gst_clear_object(&frames);
    gst_clear_object(&call->audio_mute);
    gst_clear_object(&call->audio_playback_volume);
    gst_clear_object(&call->pipeline);
    if (call->monitor) gst_device_monitor_stop(call->monitor);
    gst_clear_object(&monitor_bus);
    gst_clear_object(&call->monitor);
    gst_clear_object(&bus);
#ifdef TEYRA_CALL_MEDIA_TEST
    if (call->testing) g_atomic_int_add(&running_tests, -1);
#endif
    call_unref(call);
    return NULL;
}

int teyra_dc_start(TcCall *call) {
    if (!call || call->started || call->closing) return 0;
    call->started = TRUE;
    call_ref(call);
#ifdef TEYRA_CALL_MEDIA_TEST
    if (call->testing) g_atomic_int_inc(&running_tests);
#endif
    GThread *thread = g_thread_try_new("teyra-call", worker, call, NULL);
    if (!thread) {
#ifdef TEYRA_CALL_MEDIA_TEST
        if (call->testing) g_atomic_int_add(&running_tests, -1);
#endif
        call_unref(call);
        call->started = FALSE;
        return 0;
    }
    g_thread_unref(thread);
    return 1;
}

int teyra_dc_apply(TcCall *call, int kind, int mline, const char *payload) {
    if (!call || kind < TC_OFFER || kind > TC_END_CANDIDATES || mline < 0 || mline > 32) return 0;
    if (!text_within(payload, kind == TC_CANDIDATE ? TC_ICE_MAX : TC_SDP_MAX)) return 0;
    if (kind == TC_CANDIDATE && !g_str_has_prefix(payload, "candidate:")) return 0;
    if ((kind == TC_END_CANDIDATES) != (*payload == '\0')) return 0;
    return work(call, packet(kind, mline, payload));
}

int teyra_dc_command(TcCall *call, int kind, int value) {
    if (!call || kind < TC_MUTE || kind > TC_HOLD || value < 0) return 0;
    g_mutex_lock(&call->lock);
    gboolean supported = !call->closing && !call->error;
    if (kind == TC_CAMERA && value && (!call->ready || !call->sends_video)) supported = FALSE;
    if (kind == TC_CAMERA && value && !call->testing && !os_device(DEVICE_CAMERA)) supported = FALSE;
    if (kind == TC_NEXT_CAMERA && (!call->camera_on || call->cameras->len < 2)) supported = FALSE;
    if (kind == TC_SELECT_OUTPUT && value > 0) {
        if ((guint)value > call->outputs->len) supported = FALSE;
        else {
            const Device *entry = g_ptr_array_index(call->outputs, (guint)value - 1);
            if (!entry->object) supported = FALSE;
        }
    }
    g_mutex_unlock(&call->lock);
    if (!supported) return 0;
    Packet *request = packet(WORK_CONTROL, kind, NULL);
    request->value = value;
    return work(call, request);
}

int teyra_dc_poll(TcCall *call, char *payload, int capacity, int *length, int *mline) {
    if (!call || !payload || capacity < 0 || !length || !mline) return -1;
    g_mutex_lock(&call->lock);
    const Packet *next = g_queue_peek_head(&call->events);
    if (!next) {
        g_mutex_unlock(&call->lock);
        return 0;
    }
    int kind = next->kind;
    *length = next->payload ? (int)strlen(next->payload) : 0;
    *mline = next->mline;
    if (*length > capacity) {
        g_mutex_unlock(&call->lock);
        return -1;
    }
    if (*length) memcpy(payload, next->payload, (size_t)*length);
    free_packet(g_queue_pop_head(&call->events));
    g_mutex_unlock(&call->lock);
    return kind;
}

int teyra_dc_status(TcCall *call, int *problem, int *output, int *output_count) {
    if (!call || !problem || !output || !output_count) return -1;
    g_mutex_lock(&call->lock);
    int value = 0;
    if (call->ready) value |= TC_IS_READY;
    if (call->ready && call->sends_video && (call->testing || os_device(DEVICE_CAMERA))) value |= TC_HAS_CAMERA;
    if (call->camera_on) value |= TC_CAMERA_ON;
    if (call->remote_video) value |= TC_REMOTE_VIDEO;
    if (call->muted) value |= TC_MUTED;
    *problem = call->error;
    *output = call->output;
    *output_count = (int)call->outputs->len;
    g_mutex_unlock(&call->lock);
    return value;
}

int teyra_dc_output(TcCall *call, int index, char *name, int capacity) {
    if (!call || !name || capacity < 1 || index <= 0) return -1;
    g_mutex_lock(&call->lock);
    int result = 0;
    if ((guint)index <= call->outputs->len) {
        const Device *entry = g_ptr_array_index(call->outputs, (guint)index - 1);
        int length = (int)strlen(entry->name);
        if (entry->object && length <= capacity) {
            memcpy(name, entry->name, (size_t)length);
            result = length;
        }
    }
    g_mutex_unlock(&call->lock);
    return result;
}

int teyra_dc_frame(TcCall *call, unsigned char *pixels, int capacity) {
    const int size = TC_VIDEO_WIDTH * TC_VIDEO_HEIGHT * 4;
    if (!call || !pixels || capacity < size) return -1;
    g_mutex_lock(&call->lock);
    GstAppSink *sink = call->frames ? gst_object_ref(call->frames) : NULL;
    g_mutex_unlock(&call->lock);
    if (!sink) return 0;
    GstSample *sample = gst_app_sink_try_pull_sample(sink, 0);
    gst_object_unref(sink);
    if (!sample) return 0;
    GstVideoInfo info;
    GstVideoFrame frame;
    int copied = -1;
    if (gst_video_info_from_caps(&info, gst_sample_get_caps(sample))
        && GST_VIDEO_INFO_FORMAT(&info) == GST_VIDEO_FORMAT_RGBA
        && GST_VIDEO_INFO_WIDTH(&info) == TC_VIDEO_WIDTH && GST_VIDEO_INFO_HEIGHT(&info) == TC_VIDEO_HEIGHT
        && gst_video_frame_map(&frame, &info, gst_sample_get_buffer(sample), GST_MAP_READ)) {
        const unsigned char *base = GST_VIDEO_FRAME_PLANE_DATA(&frame, 0);
        gint stride = GST_VIDEO_FRAME_PLANE_STRIDE(&frame, 0);
        if (stride >= TC_VIDEO_WIDTH * 4) {
            for (int y = 0; y < TC_VIDEO_HEIGHT; y++) {
                memcpy(pixels + (size_t)y * TC_VIDEO_WIDTH * 4, base + (size_t)y * (size_t)stride, TC_VIDEO_WIDTH * 4);
            }
            copied = size;
        }
        gst_video_frame_unmap(&frame);
    }
    gst_sample_unref(sample);
    return copied;
}

void teyra_dc_close(TcCall *call) {
    if (!call) return;
    g_mutex_lock(&call->lock);
    call->closing = TRUE;
    call->ready = FALSE;
    g_cond_signal(&call->wake);
    g_mutex_unlock(&call->lock);
    call_unref(call);
}
