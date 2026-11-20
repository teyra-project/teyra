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
extern int32_t vr_ui_semantic_text(uint64_t, const uint8_t *, size_t, double, double, double, double);
extern int32_t vr_ui_button(uint64_t, const uint8_t *, size_t, double, double, double, double);
extern int32_t vr_ui_input(uint64_t, const uint8_t *, size_t, const uint8_t *, size_t, double, double, double, double, double, double, double);
extern int32_t ui_semantics(uint64_t, int32_t, uint32_t, const uint8_t *, size_t, double, double, double);
extern int32_t ui_ax_required(void);
extern int32_t ui_ax_snapshot(void *, uint64_t);
extern int32_t vr_ui_semantics_active(void);

typedef struct { int frames, snapshots, wrong; } State;
static int64_t next_wake(void *context) { (void)context; return -1; }
static uint32_t read32(const uint8_t *bytes, size_t at) {
    return (uint32_t)bytes[at] | (uint32_t)bytes[at + 1] << 8 | (uint32_t)bytes[at + 2] << 16 | (uint32_t)bytes[at + 3] << 24;
}
static int32_t event(void *context, const UiEvent *event) {
    State *state = context;
    if (event->kind == 1) {
        static const uint8_t title[] = "Accessible desktop";
        static const uint8_t save[] = "Save";
        static const uint8_t name[] = "Name";
        static const uint8_t value[] = "Ada";
        if (vr_ui_semantics_active() != 1) { state->wrong += 1; return 2; }
        if (!vr_ui_clear(UINT32_C(0xff101010))) return -1;
        if (!vr_ui_semantic_text(1, title, sizeof(title) - 1, 4, 4, 100, 20)) return -1;
        if (!vr_ui_button(2, save, sizeof(save) - 1, 4, 30, 60, 24)) return -1;
        if (!ui_semantics(2, 1, 0, NULL, 0, 0, 0, 0)) return -1;
        if (!vr_ui_input(3, name, sizeof(name) - 1, value, sizeof(value) - 1, 4, 60, 100, 24, 8, 64, 16)) return -1;
        if (!ui_semantics(3, 7, 128 | 2, (const uint8_t *)"Ada", 3, 0, 0, 0)) return -1;
        state->frames += 1;
        return 4;
    }
    if (event->kind == 12 && state->frames != 0) {
        const int32_t required = ui_ax_required();
        uint8_t small[8];
        if (ui_ax_snapshot(small, sizeof(small)) != -2) state->wrong += 1;
        uint8_t buffer[8192];
        const int32_t length = ui_ax_snapshot(buffer, sizeof(buffer));
        if (length <= 0 || length != required) { state->wrong += 1; return 2; }
        if (buffer[0] != 'V' || buffer[1] != 'Y' || buffer[2] != 'A' || buffer[3] != 'X') state->wrong += 1;
        if (read32(buffer, 4) != 1 || read32(buffer, 8) != 3) state->wrong += 1;
        state->snapshots += 1;
        return 2;
    }
    return 0;
}
int main(void) {
    static const uint8_t title[] = "Veyra accessibility probe";
    State state = {0};
    int32_t result = vr_ui_run(event, &state, title, sizeof(title) - 1, 160, 100, next_wake);
    if (result != 0 || state.frames != 1 || state.snapshots != 1 || state.wrong != 0) {
        fprintf(stderr, "accessibility probe failed: %d %d %d %d\n", result, state.frames, state.snapshots, state.wrong);
        return 1;
    }
    puts("DESKTOP_AX_SNAPSHOT_OK");
    return 0;
}
