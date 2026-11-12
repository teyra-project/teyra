#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    int32_t kind, code;
    uint64_t key;
    double x, y, width, height, scale, seconds;
    const uint8_t *text;
    size_t text_len;
    int32_t flags, selection_anchor, selection_focus;
} UiEvent;
typedef int32_t (*Callback)(void *, const UiEvent *);
typedef int64_t (*NextWake)(void *);
extern int32_t vr_ui_run(Callback, void *, const uint8_t *, size_t, int32_t, int32_t, NextWake);
extern int32_t vr_ui_clear(uint32_t);
extern int32_t vr_ui_rect(double, double, double, double, double, uint32_t);
extern int32_t vr_ui_button(uint64_t, const uint8_t *, size_t, double, double, double, double);
extern int32_t vr_ui_text(const uint8_t *, size_t, double, double, double, double, uint32_t);

typedef struct { int frames, key, clicks, smoke; } State;
static int64_t next_wake(void *context) { (void)context; return -1; }
static int32_t event(void *context, const UiEvent *event) {
    State *state = context;
    if (event->kind == 1) {
        static const uint8_t label[] = "Test button";
        static const uint8_t text[] = {'V','e','y','r','a',' ',0xce,0xa9};
        if (!vr_ui_clear(UINT32_C(0xff123456)) || !vr_ui_rect(5, 5, 40, 40, 0, UINT32_C(0xffff0000))
            || !vr_ui_button(42, label, sizeof(label) - 1, 5, 5, 40, 40)
            || !vr_ui_text(text, sizeof(text), 60, 65, 90, 16, UINT32_C(0xffffffff))) return -1;
        if (!state->frames++) { puts("WINDOW_FRAME_READY"); fflush(stdout); }
        if (state->smoke) return 2;
    }
    if (event->kind == 13 && event->key == 42) {
        state->clicks++;
        puts("SOFTWARE_BUTTON_CLICKED"); fflush(stdout);
    }
    if (event->kind == 6 && event->code == 27) { state->key = 1; return 2; }
    return 0;
}
int main(int argc, char **argv) {
    static const uint8_t title[] = "Veyra Software Probe";
    State state = {0};
    state.smoke = argc == 2 && strcmp(argv[1], "--smoke") == 0;
    int32_t result = vr_ui_run(event, &state, title, sizeof(title) - 1, 160, 100, next_wake);
    if (result != 0 || !state.frames || (!state.smoke && (!state.key || state.clicks != 1))) {
        fprintf(stderr, "window probe failed: %d %d %d %d\n", result, state.frames, state.key, state.clicks);
        return 1;
    }
    puts(state.smoke ? "SOFTWARE_WINDOW_SMOKE_OK" : "SOFTWARE_WINDOW_EVENTS_OK");
    return 0;
}
