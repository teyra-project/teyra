// cc desktop_scroll_probe.c -I/path/include -L/path/lib -lSDL3 -lteyra_ui_native -o scroll-probe
// TEYRA_UI_GPU=trace ./scroll-probe 60 3
// The last argument selects stable (0), changing (1), 128/300/800 rows
// (2/3/4), selection (5), trackpad burst (6), or a long label (7).
// In mode 3 the number of uploads should track the visible rows, never
// the number of submitted rows per frame. Modes 5 and 7 should not read
// the framebuffer back. The probe does not assume an absolute frame rate.
// Send SDL wheel packets through the desktop window, scheduler, text,
// semantics and renderer. One batch per logical frame. The service may
// wake early for expose or focus, so only count a fully delivered batch.
#include <SDL3/SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif
typedef struct {
    int32_t kind, code;
    uint64_t key;
    double x, y, width, height, scale, seconds;
} Event;
extern int vr_ui_run(int (*)(void *, const Event *), void *, const char *, size_t, int, int,
                     int64_t (*)(void *));
extern int vr_ui_clear(uint32_t);
extern int vr_ui_rect(double, double, double, double, double, uint32_t);
extern int vr_ui_clip_push(double, double, double, double);
extern int vr_ui_clip_pop(void);
extern int vr_ui_text(const char *, size_t, double, double, double, double, uint32_t);
extern double vr_ui_measure_text(const char *, size_t, double, double, uint32_t);
extern uint64_t ui_image_create(const uint8_t *, uint64_t, uint64_t, uint64_t);
extern int ui_image_release(uint64_t);
extern int ui_image_draw(uint64_t, double, double, double, double);

static int frames, target, failed, mode;
static double previous_time;
static double previous_cpu;
static double intervals[100000], seconds[100000];

static uint64_t image;
static double wall;
static double cpu;
static double process_seconds(void) {
#ifdef _WIN32
    // The Windows CRT clock measures elapsed time, including waits for VSYNC.
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
        return -1;
    ULARGE_INTEGER k, u;
    k.LowPart = kernel.dwLowDateTime;
    k.HighPart = kernel.dwHighDateTime;
    u.LowPart = user.dwLowDateTime;
    u.HighPart = user.dwHighDateTime;
    return (double)(k.QuadPart + u.QuadPart) * 1e-7;
#else
    return (double)clock() / CLOCKS_PER_SEC;
#endif
}
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            fprintf(stderr, "failed %s:%d %s (%s)\n", __FILE__, __LINE__, #expr, SDL_GetError());            \
            failed = 1;                                                                                      \
            return -1;                                                                                       \
        }                                                                                                    \
    } while (0)

extern int vr_ui_semantic_text(uint64_t, const char *, uint64_t, double, double, double, double);
extern int vr_ui_button(uint64_t, const char *, uint64_t, double, double, double, double);
extern int vr_ui_selection(const char *, uint64_t, double, double, double, double, uint32_t, uint32_t, int,
                           int);
extern int vr_ui_caret(const char *, uint64_t, double, double, uint32_t, int, int, int, double *);
extern int ui_ax_count(void);
static int wheel = 0, idles = 0, issued = 0, check_count = 0;
static double offset = 0, draw_sum = 0;
static double draw_samples[100000];
static int draw(void *ctx, const Event *e) {
    (void)ctx;
    if (e->kind == 5) {
        ++wheel;
        CHECK(wheel <= issued);
        const double expected =
            (mode == 6 ? 1.0 : (frames % 16 < 8 ? 1.0 : -1.0)) * 8.0 / (mode == 6 ? 96 : 8);
        CHECK(e->y - expected < 0.00001 && e->y - expected > -0.00001);
        offset += e->y;
        return wheel == issued;
    }
    if (e->kind == 12) {
        if (check_count) {
            CHECK(ui_ax_count() == check_count);
            check_count = 0;
        }
        ++idles;
        return 0;
    }
    if (e->kind != 1)
        return 0;
    const int early = wheel < issued;
    if (frames == 0) {
        const uint8_t rgba[] = {128, 0, 0, 128};
        image = ui_image_create(rgba, 4, 1, 1);
        CHECK(image);
    }
    const double t = e->seconds, c = process_seconds();
    CHECK(c >= 0);
    if (!early && frames == 6) {
        wall = t;
        cpu = c;
    }
    if (!early && frames > 6) {
        intervals[frames - 7] = (t - previous_time) * 1000;
        seconds[frames - 7] = (c - previous_cpu) * 1000;
    }
    if (!early) {
        previous_time = t;
        previous_cpu = c;
    }
    const int count = (mode == 2 ? 128 : (mode == 3 ? 300 : (mode == 4 ? 800 : 24)));
    const int base = mode == 0 ? 0 : (mode == 1 ? frames * count : frames / 3);
    CHECK(vr_ui_clear(0xff191924));
    CHECK(vr_ui_clip_push(10, 30, 900, 740));
    for (int i = 0; i < count; i++) {
        const double y = 36 + i * 32 - (mode == 6 ? ((frames * 7) % 32) : offset);
        const double x = 21.0;
        CHECK(vr_ui_rect(x, y, 870.0, 30, 7, 0xff333344));
        char label[320];
        const int n = snprintf(label, sizeof label, "Привет · сообщение №%04d · 👋 Hello! · 14:32", base + i);
        const double h = vr_ui_measure_text(label, n, 475, 14, 0xffffffff);
        CHECK(h > 0.0);
        CHECK(vr_ui_text(label, n, x + 10, y + 4, 475, 14, 0xffffffff));
        CHECK(vr_ui_semantic_text(0, label, n, x + 10, y + 4, 475, h));
        CHECK(vr_ui_button(i + 1, "action", 6, 744, y + 4, 90, 24));
        CHECK(ui_image_draw(image, 842, y + 1, 28, 28) == 1);
    }
    CHECK(vr_ui_clip_pop());
    if (mode == 5) {
        const char *msg = "Input: selection and caret should stay on the GPU";
        double rect[8] = {0};
        CHECK(vr_ui_caret(msg, strlen(msg), 760, 16, 0xffffffff, 3, 19, 1, &rect[0]));
        CHECK(vr_ui_selection(msg, strlen(msg), 32, 790, 760, 16, 0xffffffff, 0x887855cc, 3, 19));
        CHECK(vr_ui_text(msg, strlen(msg), 32, 790, 760, 16, 0xffffffff));
    }
    if (mode == 7) {
        char big[4400];
        memset(big, 'x', sizeof big);
        CHECK(vr_ui_text(big, sizeof big, 32, 790, 760, 14, 0xffffffff));
    }
    check_count = 2 * count;
    if (early)
        return 0;
    if (frames > 6) {
        draw_samples[frames - 7] = (process_seconds() - c) * 1000;
        draw_sum += draw_samples[frames - 7];
    }
    ++frames;
    if (frames == target + 7) {
        printf(
            "mode=%d rows=%d frames=%d wheel=%d idle=%d dy=%.3f ms_wall=%.4f ms_cpu=%.4f ms_draw_cpu=%.4f\n",
            mode, count, target, wheel, idles, offset, 1000 * (t - wall) / target, 1000 * (c - cpu) / target,
            draw_sum / target);
        CHECK(ui_image_release(image));
        return 2;
    }
    int windows = 0;
    SDL_Window **all = SDL_GetWindows(&windows);
    CHECK(windows > 0);
    SDL_WindowID id = SDL_GetWindowID(all[0]);
    SDL_free(all);
    const int batch = mode == 6 ? 96 : 8;
    issued += batch;
    for (int j = 0; j < batch; ++j) {
        SDL_Event event = {0};
        event.type = SDL_EVENT_MOUSE_WHEEL;
        event.wheel.windowID = id;
        event.wheel.which = 1;
        event.wheel.y = (float)((mode == 6 ? 1.0 : (frames % 16 < 8 ? 1.0 : -1.0)) / (4 * batch));
        event.wheel.mouse_x = 250;
        event.wheel.mouse_y = 340;
        CHECK(SDL_PushEvent(&event));
    }
    return 0;
}
static int64_t wake(void *ctx) {
    (void)ctx;
    return -1;
}
int main(int argc, char **argv) {
    if (argc != 3)
        return 2;
    target = atoi(argv[1]);
    mode = atoi(argv[2]);
    if (target < 1 || target > 100000 || mode < 0 || mode > 7)
        return 2;
    int r = vr_ui_run(draw, NULL, "Scroll benchmark", 16, 960, 860, wake);
    if (r || failed || frames != target + 7 || wheel != issued ||
        wheel != (target + 6) * (mode == 6 ? 96 : 8))
        return 1;
    for (int i = 0; i < target; i++)
        printf("%d,%d,%.6f,%.6f,%.6f\n", mode, i, intervals[i], seconds[i], draw_samples[i]);
    puts("OK");
    return 0;
}
