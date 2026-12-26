// Optional FFV1/NUT writer. Teyra owns paths, cancellation and publication.
// All libav structs stay on this side of the ABI. No native I/O opens a URL.
#include <errno.h>
#include <stdint.h>
#include <string.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/mem.h>

#if LIBAVFORMAT_VERSION_INT != AV_VERSION_INT(63, 1, 102) || \
    LIBAVCODEC_VERSION_INT != AV_VERSION_INT(63, 1, 102) || \
    LIBAVUTIL_VERSION_INT != AV_VERSION_INT(61, 1, 102)
#error "The FFV1 adapter requires FFmpeg 9.0.2 headers"
#endif

#ifdef _WIN32
#define API __declspec(dllexport)
#else
#define API __attribute__((visibility("default")))
#endif

enum { IO_SIZE = 16384, FILE_LIMIT = 67108864, MAX_FRAMES = 4096 };
enum { CODEC_ERROR = -1, TOO_LARGE = -2, BAD_TIMESTAMP = -3 };

typedef struct {
    AVFormatContext *format;
    AVCodecContext *codec;
    AVFrame *frame;
    AVPacket *packet;
    AVStream *stream;
    AVIOContext *io;
    uint8_t *output;
    int capacity, used, limit, error;
    int frames, packets, finished;
    int64_t previous;
} Writer;

API int teyra_ffv1_abi(void) {
    return avformat_version() == LIBAVFORMAT_VERSION_INT &&
           avcodec_version() == LIBAVCODEC_VERSION_INT &&
           avutil_version() == LIBAVUTIL_VERSION_INT &&
           avcodec_find_encoder_by_name("ffv1") != NULL &&
           av_guess_format("nut", NULL, NULL) != NULL;
}

API void teyra_ffv1_close(Writer *w) {
    if (!w) return;
    av_packet_free(&w->packet);
    av_frame_free(&w->frame);
    avcodec_free_context(&w->codec);
    if (w->format) w->format->pb = NULL;
    avformat_free_context(w->format);
    if (w->io) {
        av_freep(&w->io->buffer);
        avio_context_free(&w->io);
    }
    av_free(w->output);
    av_free(w);
}

static int append(void *opaque, const uint8_t *src, int size) {
    Writer *w = opaque;
    if (size < 0 || size > w->limit - w->used) {
        w->error = TOO_LARGE;
        return AVERROR(ENOSPC);
    }
    if (size == 0) return 0;
    int total = w->used + size;
    if (total > w->capacity) {
        int capacity = w->capacity ? w->capacity * 2 : IO_SIZE;
        if (capacity < total) capacity = total;
        if (capacity > w->limit) capacity = w->limit;
        void *next = av_realloc(w->output, (size_t)capacity);
        if (!next) {
            w->error = CODEC_ERROR;
            return AVERROR(ENOMEM);
        }
        w->capacity = capacity;
        w->output = next;
    }
    memcpy(w->output + w->used, src, (size_t)size);
    w->used = total;
    return size;
}

API Writer *teyra_ffv1_open(int width, int height, int num, int den, int limit) {
    if (!teyra_ffv1_abi() || width < 1 || width > 4096 || height < 1 || height > 4096 ||
        width * height > 1048576 || num < 1 || num > 1000000000 ||
        den < 1 || den > 1000000000 || limit < 1 || limit > FILE_LIMIT) return NULL;

    Writer *w = av_mallocz(sizeof(*w));
    if (!w) return NULL;
    w->limit = limit;
    const AVCodec *codec = avcodec_find_encoder_by_name("ffv1");
    if (avformat_alloc_output_context2(&w->format, NULL, "nut", NULL) < 0) goto fail;
    w->stream = avformat_new_stream(w->format, NULL);
    w->codec = avcodec_alloc_context3(codec);
    w->packet = av_packet_alloc();
    w->frame = av_frame_alloc();
    if (!w->stream || !w->codec || !w->packet || !w->frame) goto fail;

    w->codec->width = width;
    w->codec->height = height;
    w->codec->pix_fmt = AV_PIX_FMT_BGRA;
    w->codec->time_base = (AVRational){num, den};
    w->codec->thread_count = 1;
    // Automatic slice selection can reject a one-pixel-wide frame.
    w->codec->slices = 1;
    if (w->format->oformat->flags & AVFMT_GLOBALHEADER)
        w->codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (avcodec_open2(w->codec, codec, NULL) < 0) goto fail;
    w->stream->time_base = w->codec->time_base;
    if (avcodec_parameters_from_context(w->stream->codecpar, w->codec) < 0) goto fail;
    w->frame->format = w->codec->pix_fmt;
    w->frame->width = width;
    w->frame->height = height;
    if (av_frame_get_buffer(w->frame, 32) < 0) goto fail;

    uint8_t *scratch = av_malloc(IO_SIZE);
    if (!scratch) goto fail;
    w->io = avio_alloc_context(scratch, IO_SIZE, 1, w, NULL, append, NULL);
    if (!w->io) {
        av_free(scratch);
        goto fail;
    }
    w->format->pb = w->io;
    w->format->flags |= AVFMT_FLAG_CUSTOM_IO | AVFMT_FLAG_BITEXACT;
    if (avformat_write_header(w->format, NULL) < 0 && !w->error) goto fail;
    // Retain the error so even a header that exceeds the cap reports TOO_LARGE.
    return w;
fail:
    teyra_ffv1_close(w);
    return NULL;
}

static int drain(Writer *w, int flushing) {
    for (;;) {
        int status = avcodec_receive_packet(w->codec, w->packet);
        if (status == AVERROR(EAGAIN)) return flushing ? CODEC_ERROR : 0;
        if (status == AVERROR_EOF) return flushing ? 0 : CODEC_ERROR;
        if (status < 0) return CODEC_ERROR;
        // avformat_write_header may have chosen a different stream time base.
        av_packet_rescale_ts(w->packet, w->codec->time_base, w->stream->time_base);
        w->packet->stream_index = w->stream->index;
        if (w->packet->pts < 0 || (w->packets && w->packet->pts <= w->previous))
            return BAD_TIMESTAMP;
        w->previous = w->packet->pts;
        status = av_interleaved_write_frame(w->format, w->packet);
        if (w->error) return w->error;
        if (status < 0 || w->io->error < 0) return CODEC_ERROR;
        ++w->packets;
    }
}

API int teyra_ffv1_push(Writer *w, const uint8_t *rgba, int length, int64_t pts) {
    if (!w || w->finished || !rgba || w->frames >= MAX_FRAMES) return CODEC_ERROR;
    if (w->error) return w->error;
    const int width = w->codec->width, height = w->codec->height;
    if (length != width * height * 4 || av_frame_make_writable(w->frame) < 0) return CODEC_ERROR;
    if (pts < 0) return BAD_TIMESTAMP;
    w->frame->pts = pts;
    for (int y = 0; y < height; ++y) {
        uint8_t *dst = w->frame->data[0] + y * w->frame->linesize[0];
        for (int x = 0; x < width; ++x, rgba += 4, dst += 4) {
            dst[0] = rgba[2];
            dst[1] = rgba[1];
            dst[2] = rgba[0];
            dst[3] = rgba[3];
        }
    }
    // Every successful send is drained to EAGAIN before accepting a new frame.
    if (avcodec_send_frame(w->codec, w->frame) < 0) return CODEC_ERROR;
    ++w->frames;
    return drain(w, 0);
}

API int teyra_ffv1_finish(Writer *w) {
    if (!w || w->finished || !w->frames) return CODEC_ERROR;
    if (w->error) return w->error;
    if (avcodec_send_frame(w->codec, NULL) < 0) return CODEC_ERROR;
    int status = drain(w, 1);
    if (status < 0) return status;
    status = av_write_trailer(w->format);
    avio_flush(w->io);
    if (w->error) return w->error;
    if (status < 0 || w->io->error < 0 || w->used == 0 || w->frames != w->packets)
        return CODEC_ERROR;
    w->finished = 1;
    return w->packets;
}

API int teyra_ffv1_length(const Writer *w) { return w && w->finished ? w->used : 0; }
API const uint8_t *teyra_ffv1_data(const Writer *w) { return w && w->finished ? w->output : NULL; }
