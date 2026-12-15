// Check clipping, selection and reset on the desktop service. Run once
// with TEYRA_UI_GPU=trace on a real SDL renderer and again with
// TEYRA_UI_GPU=off to check the last frame presented by Cairo.
// cc desktop_clip_probe.c -I/path/include -L/path/lib -lSDL3 -lteyra_ui_native -o clip-probe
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

extern int vr_ui_selection(const char *, uint64_t, double, double, double, double, uint32_t, uint32_t, int,
                           int);
static int frames, failed, cpu;
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr)) {                                                                                       \
            fprintf(stderr, "failed %s:%d %s (%s)\n", __FILE__, __LINE__, #expr, SDL_GetError());            \
            failed = 1;                                                                                      \
            return -1;                                                                                       \
        }                                                                                                    \
    } while (0)

static int pixel(SDL_Surface *s, double scale, int x, int y, int r, int g, int b) {
    Uint8 actual[4] = {0};
    if (!SDL_ReadSurfacePixel(s, (int)(x * scale), (int)(y * scale), actual, actual + 1, actual + 2,
                              actual + 3))
        return 0;
    if (abs(actual[0] - r) <= 3 && abs(actual[1] - g) <= 3 && abs(actual[2] - b) <= 3)
        return 1;
    fprintf(stderr, "pixel %d,%d expected %d %d %d got %u %u %u\n", x, y, r, g, b, actual[0], actual[1],
            actual[2]);
    return 0;
}

// In surface mode the draw callback still sees the previously presented
// frame. The SDL renderer instead exposes the current command stream.
static int verify(SDL_Window *win, double scale) {
    SDL_Surface *s = NULL;
    if (cpu)
        s = SDL_GetWindowSurface(win);
    else {
        SDL_Renderer *renderer = SDL_GetRenderer(win);
        CHECK(renderer && strcmp(SDL_GetRendererName(renderer), "software"));
        s = SDL_RenderReadPixels(renderer, NULL);
    }
    CHECK(s);
    CHECK(pixel(s, scale, 12, 12, 0, 0, 255));
    CHECK(pixel(s, scale, 50, 10, 255, 0, 0));
    CHECK(pixel(s, scale, 50, 30, 128, 127, 0));
    CHECK(pixel(s, scale, 96, 26, 255, 0, 0));
    CHECK(pixel(s, scale, 103, 31, 0, 0, 255));
    CHECK(pixel(s, scale, 27, 68, 0, 255, 0));
    CHECK(pixel(s, scale, 120, 68, 0, 0, 255));
    CHECK(pixel(s, scale, 165, 33, 255, 0, 255));
    // A recycled texture must show the new frame, including after device reset.
    int expected = (frames - (cpu ? 1 : 0)) % 2;
    CHECK(pixel(s, scale, 228, 65, expected ? 255 : 0, expected ? 0 : 255, 0));
    // A partially clipped label must keep its visible ink.
    int white = 0;
    for (int y = (int)(100 * scale); y < (int)(153 * scale); ++y) {
        for (int x = 0; x < (int)(180 * scale); ++x) {
            Uint8 c[4] = {0};
            CHECK(SDL_ReadSurfacePixel(s, x, y, c, c + 1, c + 2, c + 3));
            if (c[0] > 120 && c[1] > 120 && c[2] > 120) {
                CHECK(x >= (int)(44 * scale) && x < (int)(112 * scale + 1));
                ++white;
            }
        }
    }
    CHECK(white > 12);
    if (!cpu)
        SDL_DestroySurface(s);
    return 0;
}

static int draw(void *ctx, const Event *e) {
    (void)ctx;
    if (e->kind != 1)
        return 0;
    int count = 0;
    SDL_Window **all = SDL_GetWindows(&count);
    CHECK(count > 0);
    SDL_Window *win = all[0];
    SDL_free(all);
    if (cpu && frames)
        CHECK(verify(win, e->scale) == 0);
    CHECK(vr_ui_clear(0xff0000ff));
    CHECK(vr_ui_clip_push(20, 0, 80, 48));
    CHECK(vr_ui_rect(0, 0, 180, 80, 6, 0xffff0000));
    CHECK(vr_ui_clip_push(24, 20, 55, 25));
    CHECK(vr_ui_clear(0xff00ff00));
    CHECK(vr_ui_rect(30, 25, 45, 18, 0, 0x80ff0000));
    // A disjoint nested clip must not suppress the restored parent.
    CHECK(vr_ui_clip_push(100, 80, 10, 15));
    CHECK(vr_ui_rect(0, 0, 180, 90, 0, 0xffffffff));
    CHECK(vr_ui_clip_pop());
    CHECK(vr_ui_clip_pop());
    CHECK(vr_ui_rect(92, 18, 26, 16, 0, 0xffff0000));
    CHECK(vr_ui_clip_pop());
    CHECK(vr_ui_selection("        ", 8, 24, 62, 150, 16, 0xffffffff, 0xff00ff00, 0, 8));
    CHECK(vr_ui_rect(143, 20, 34, 30, 0, 0xffff00ff));
    CHECK(vr_ui_clip_push(44, 100, 68, 53));
    const char *message = "MMMMMMMMMMMMMM";
    CHECK(vr_ui_measure_text(message, strlen(message), 500, 20, 0xffffffff) > 0);
    CHECK(vr_ui_text(message, strlen(message), 12, 110, 500, 20, 0xffffffff));
    CHECK(vr_ui_clip_pop());
    // Validate handles even for clipped commands; exercise renderer reset.
    const uint8_t rgba[] = {128, 0, 0, 128};
    uint64_t image = ui_image_create(rgba, 4, 1, 1);
    CHECK(image);
    CHECK(ui_image_draw(image, 700, 0, 10, 10) == 1);
    CHECK(ui_image_release(image));
    CHECK(ui_image_draw(image, 700, 0, 10, 10) == -1);
    // Transfer a fresh image, release it before present, and reuse the same
    // dimensions on the next frame. Overflow the release journal once.
    const uint8_t frame[] = {frames % 2 ? 255 : 0, frames % 2 ? 0 : 255, 0, 255};
    image = ui_image_create(frame, 4, 1, 1);
    CHECK(image && ui_image_draw(image, 208, 48, 40, 36) == 1);
    CHECK(ui_image_release(image) == 1);
    CHECK(ui_image_draw(image, 208, 48, 40, 36) == -1);
    if (frames == 3) {
        for (int i = 0; i < 70; ++i) {
            image = ui_image_create(frame, 4, 1, 1);
            CHECK(image && ui_image_release(image));
        }
    }
    if (!cpu)
        CHECK(verify(win, e->scale) == 0);
    if (frames == 1) {
        SDL_Event event = {0};
        event.type = SDL_EVENT_RENDER_TARGETS_RESET;
        event.render.windowID = SDL_GetWindowID(win);
        CHECK(SDL_PushEvent(&event));
    }
    return ++frames == 6 ? 2 : 1;
}

static int64_t wake(void *ctx) {
    (void)ctx;
    return -1;
}
int main(void) {
    const char *gpu = getenv("TEYRA_UI_GPU");
    cpu = gpu && !strcmp(gpu, "off");
    int r = vr_ui_run(draw, NULL, "Clip check", 10, 336, 180, wake);
    if (failed || r || frames != 6)
        return 1;
    puts("OK");
    return 0;
}
