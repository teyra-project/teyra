/* A Wayland window must not touch an unrelated X11 clipboard. */
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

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
typedef int32_t (*Receiver)(void *, const uint16_t *, size_t);
extern int32_t vr_ui_run(Callback, void *, const uint8_t *, size_t, int32_t, int32_t, NextWake);
extern int32_t vr_ui_clipboard_write(const uint16_t *, size_t);
extern int32_t vr_ui_clipboard_read(void *, Receiver);
static int32_t receive(void *context, const uint16_t *value, size_t len) {
    (void)value; (void)len; *(int *)context += 1; return 1;
}
static int64_t next_wake(void *context) { (void)context; return -1; }
static int32_t event(void *context, const UiEvent *value) {
    if (value->kind == 0) {
        static const uint16_t text[] = {'n','e','w'};
        int *calls = context;
        if (vr_ui_clipboard_write(text, 3) != 0 || vr_ui_clipboard_read(calls, receive) != 0 || *calls) return -1;
        return 2;
    }
    return 0;
}
int main(void) {
    int calls = 0;
    static const uint8_t title[] = "Veyra Wayland clipboard guard";
    int32_t result = vr_ui_run(event, &calls, title, sizeof(title) - 1, 160, 100, next_wake);
    if (result != 0 || calls) return 1;
    puts("VEYRA_WAYLAND_CLIPBOARD_GUARD_OK");
    return 0;
}
