#include "bridge.h"

#include <glib.h>
#include <stdio.h>

static int relay(TcCall *from, TcCall *to, int *control) {
    char bytes[TC_SDP_MAX + 1];
    for (int budget = 0; budget < 16; budget++) {
        int length = 0;
        int mline = 0;
        int kind = teyra_dc_poll(from, bytes, TC_SDP_MAX, &length, &mline);
        if (kind == 0) return 1;
        if (kind <= 0 || length < 0 || length > TC_SDP_MAX) return 0;
        if (kind == TC_FAILED) {
            int error = 0, output = 0, count = 0;
            (void)teyra_dc_status(from, &error, &output, &count);
            fprintf(stderr, "WebRTC provider reported %d\n", error);
            return 0;
        }
        if (kind == TC_READY) *control = 1;
        if (kind <= TC_END_CANDIDATES) {
            bytes[length] = '\0';
            if (!teyra_dc_apply(to, kind, mline, bytes)) {
                fprintf(stderr, "Could not relay signal %d\n", kind);
                return 0;
            }
        }
    }
    return 1;
}

int main(void) {
    const int frame_bytes = TC_VIDEO_WIDTH * TC_VIDEO_HEIGHT * 4;
    TcCall *caller = teyra_dc_test_create(1);
    TcCall *callee = teyra_dc_test_create(0);
    unsigned char *pixels = g_malloc((gsize)frame_bytes);
    int result = 1;
    int caller_ready = 0;
    int callee_ready = 0;
    int changed = 0;
    int saw_color = 0;
    unsigned quiet_before = 0;
    if (!caller || !callee || !teyra_dc_start(callee) || !teyra_dc_start(caller)) {
        fprintf(stderr, "Cannot open the GStreamer WebRTC test provider\n");
        goto cleanup;
    }
    gint64 end = g_get_monotonic_time() + 25 * G_TIME_SPAN_SECOND;
    while (g_get_monotonic_time() < end) {
        if (!relay(caller, callee, &caller_ready) || !relay(callee, caller, &callee_ready)) goto cleanup;
        if (caller_ready && callee_ready && !changed
            && teyra_dc_test_audio_buffers(caller, 0) >= 4
            && teyra_dc_test_audio_buffers(callee, 0) >= 4) {
            quiet_before = teyra_dc_test_audio_buffers(callee, 1);
            if (!teyra_dc_command(caller, TC_MUTE, 1) || !teyra_dc_command(caller, TC_CAMERA, 1)) {
                fprintf(stderr, "Media commands rejected after DTLS connection\n");
                goto cleanup;
            }
            changed = 1;
        }
        int error = 0, output = 0, count = 0;
        int status = teyra_dc_status(caller, &error, &output, &count);
        if (teyra_dc_frame(callee, pixels, frame_bytes) == frame_bytes) {
            for (int offset = 0; offset < frame_bytes; offset += 4) {
                if (pixels[offset] > 45 || pixels[offset + 1] > 45 || pixels[offset + 2] > 45) {
                    saw_color = 1;
                    break;
                }
            }
        }
        if (changed == 1 && saw_color && (status & TC_MUTED) && (status & TC_CAMERA_ON)
            && teyra_dc_test_audio_buffers(callee, 1) >= quiet_before + 4) {
            if (!teyra_dc_command(caller, TC_CAMERA, 0)) goto cleanup;
            changed = 2;
        }
        if (changed == 2 && !(status & TC_CAMERA_ON)) {
            puts("Desktop WebRTC received audio in both directions, decoded silence after mute and switched video");
            result = 0;
            break;
        }
        g_usleep(10000);
    }
    if (result) {
        int error, output, count;
        int a = teyra_dc_status(caller, &error, &output, &count);
        int b = teyra_dc_status(callee, &error, &output, &count);
        fprintf(stderr, "No duplex media within budget, flags %d/%d, audio buffers %u/%u, color %d\n",
            a, b, teyra_dc_test_audio_buffers(caller, 0), teyra_dc_test_audio_buffers(callee, 0), saw_color);
    }
cleanup:
    teyra_dc_close(caller);
    teyra_dc_close(callee);
    g_free(pixels);
    if (!teyra_dc_test_wait_closed()) {
        fprintf(stderr, "Media workers did not release their pipelines\n");
        return 1;
    }
    return result;
}
