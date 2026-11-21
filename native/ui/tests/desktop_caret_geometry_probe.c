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
extern int32_t vr_ui_text(const uint8_t *, size_t, double, double, double, double, uint32_t);
extern int32_t ui_caret_lines_required(const uint8_t *, uint64_t, double, double);
extern int32_t ui_caret_lines(const uint8_t *, uint64_t, double, double, void *, uint64_t);
extern int32_t ui_caret_metrics(const uint8_t *, uint64_t, double, double, int32_t, void *);
extern int32_t ui_ime_candidate_apply(double,double,double,double,double,double,double);
extern int32_t ui_ime_candidate_backend(void);

typedef struct { int frames, checked, wrong; } State;
static int64_t next_wake(void *context) { (void)context; return -1; }
static double read64(const uint8_t *bytes, size_t at) {
    double value = 0.0;
    memcpy(&value, bytes + at, sizeof(value));
    return value;
}
static int32_t event(void *context, const UiEvent *event) {
    State *state = context;
    if (event->kind == 1) {
        if (!vr_ui_clear(UINT32_C(0xff101010))) return -1;
        if (!vr_ui_text((const uint8_t *)"one\ntwo\nthree", 13, 4, 4, 160, 18, UINT32_C(0xffffffff))) return -1;
        const int32_t required = ui_caret_lines_required((const uint8_t *)"one\ntwo\nthree", 13, 160, 18);
        if (required < 3) { state->wrong += 1; return 2; }
        uint8_t buffer[60 * 48];
        if (ui_caret_lines((const uint8_t *)"one\ntwo\nthree", 13, 160, 18, buffer, 48) != -2) state->wrong += 1;
        const int32_t count = ui_caret_lines((const uint8_t *)"one\ntwo\nthree", 13, 160, 18, buffer, sizeof(buffer));
        if (count != required) state->wrong += 1;
        for (int32_t index = 0; index < count; index += 1) {
            const uint8_t *line = buffer + (size_t)index * 48;
            const double start = read64(line, 0);
            const double end = read64(line, 8);
            const double x = read64(line, 16);
            const double y = read64(line, 24);
            const double width = read64(line, 32);
            const double height = read64(line, 40);
            if (!(end >= start) || !(width >= 0.0) || !(height > 0.0)) state->wrong += 1;
            if (y < 0.0 || x < 0.0) state->wrong += 1;
        }
        double metrics[6] = {0, 0, 0, 0, 0, 0};
        if (ui_caret_metrics((const uint8_t *)"one\ntwo\nthree", 13, 160, 18, 5, metrics) != 1) state->wrong += 1;
        if (metrics[3] < 1.0) state->wrong += 1;
        if (ui_ime_candidate_backend() != 3) state->wrong += 1;
        const int32_t applied = ui_ime_candidate_apply(4.0, 4.0, 1.0, 18.0, 220.0, 120.0, 4.0);
        if (applied < 0) state->wrong += 1;
        state->checked += 1;
        state->frames += 1;
        return 4;
    }
    if (event->kind == 12) { return 2; }
    return 0;
}
int main(void) {
    static const uint8_t title[] = "Veyra caret geometry probe";
    State state = {0};
    const int32_t result = vr_ui_run(event, &state, title, sizeof(title) - 1, 220, 120, next_wake);
    if (result != 0 || state.frames != 1 || state.checked != 1 || state.wrong != 0) {
        fprintf(stderr, "caret geometry probe failed: %d %d %d %d\n", result, state.frames, state.checked, state.wrong);
        return 1;
    }
    puts("DESKTOP_CARET_GEOMETRY_OK");
    return 0;
}
