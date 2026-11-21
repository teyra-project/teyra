#include <stdint.h>
#include <stddef.h>
#include <stdio.h>

// These optional ABI exports are pure: they do not need a window, SDL or a
// Cairo surface. A caret measurement without a committed draw must fail closed.
extern int32_t ui_caret_metrics(const uint8_t *, size_t, double, double, int32_t, double *);
extern int32_t ui_ime_candidate_rect(double, double, double, double, double, double, double, double, double, double, double, double *);
extern int32_t ui_ax_bridge_available(void);
extern int32_t ui_ax_bridge_version(void);
extern int32_t ui_ax_abi_version(void);
extern int32_t ui_backdrop_blur(double, double, double, double, double);
extern int32_t ui_ax_atspi_version(void);
extern int32_t ui_ax_atspi_started(void);
extern int32_t ui_ax_atspi_stop(void);
extern int32_t ui_ax_uia_server_available(void);
extern uint64_t ui_ax_uia_server_root(void);
extern int32_t ui_ax_uia_server_release(void);
extern uint64_t ui_ax_uia_dispatch_get_object(uint64_t, uint64_t, int64_t);
extern int32_t ui_caret_lines_required(const uint8_t *, uint64_t, double, double);
extern int32_t ui_caret_lines(const uint8_t *, uint64_t, double, double, void *, uint64_t);
extern int32_t ui_ime_candidate_apply(double, double, double, double, double, double, double);
extern int32_t ui_ime_candidate_backend(void);
extern int32_t ui_ax_uia_server_pattern_handlers(uint64_t, uint64_t, uint64_t, uint64_t, uint64_t);
extern int32_t ui_ax_uia_server_advised_events(void);
extern int32_t ui_ax_uia_server_raise_event(uint64_t, int32_t);
extern int32_t ui_ax_uia_server_text_selection(uint64_t, int32_t, int32_t);

static int same(double left, double right) { return left > right - 0.001 && left < right + 0.001; }
int main(void) {
    int wrong = 0;
    if (ui_ax_bridge_version() != 1) wrong += 1;
    if (ui_ax_abi_version() != 1) wrong += 1;
    const int32_t bridge = ui_ax_bridge_available();
    if (bridge < 0 || bridge > 2) wrong += 1;
    double candidate[6] = {0};
    if (ui_ime_candidate_rect(100, 150, 1, 18, 0, 0, 300, 200, 120, 80, 4, candidate) != 1) wrong += 1;
    if (!same(candidate[0], 100) || !same(candidate[1], 66) || !same(candidate[2], 120) || !same(candidate[3], 80)) wrong += 1;
    if (!same(candidate[4], 1) || !same(candidate[5], 0)) wrong += 1;
    double clamped[6] = {0};
    if (ui_ime_candidate_rect(290, 60, 1, 18, 0, 0, 300, 200, 120, 180, 4, clamped) != 1) wrong += 1;
    if (!same(clamped[5], 1) || !same(clamped[0], 180) || !same(clamped[1], 20)) wrong += 1;
    static const uint8_t text[] = "alpha";
    double metrics[6] = {0};
    if (ui_caret_metrics(text, sizeof(text) - 1, 100, 12, 2, metrics) != 0) wrong += 1;
    if (ui_backdrop_blur(0, 0, 10, 10, 8) != 0) wrong += 1;
    if (ui_ax_atspi_version() != 1) wrong += 1;
    if (ui_ax_atspi_started() != 0) wrong += 1;
    if (ui_ax_atspi_stop() != 0) wrong += 1;
    if (ui_ax_uia_server_available() != 0) wrong += 1;
    if (ui_ax_uia_server_root() != 0) wrong += 1;
    if (ui_ax_uia_server_release() != 0) wrong += 1;
    if (ui_ax_uia_dispatch_get_object(1, 0, -25) != 0) wrong += 1;
    if (ui_ax_uia_server_pattern_handlers(0, 0, 0, 0, 0) != 1) wrong += 1;
    if (ui_ax_uia_server_advised_events() != 0) wrong += 1;
    if (ui_ax_uia_server_raise_event(1, 20005) != 0) wrong += 1;
    if (ui_ax_uia_server_text_selection(1, 0, 1) != 0) wrong += 1;
    if (ui_caret_lines_required(text, sizeof(text) - 1, 100, 12) != -1) wrong += 1;
    if (ui_caret_lines(text, sizeof(text) - 1, 100, 12, candidate, sizeof(candidate)) != -1) wrong += 1;
    if (ui_ime_candidate_apply(0, 0, 1, 1, 300, 200, 4) != -1) wrong += 1;
    if (ui_ime_candidate_backend() != 3) wrong += 1;
    if (ui_ime_candidate_rect(0, 0, 1, 1, 0, 0, 300, 200, 400, 80, 4, candidate) != 0) wrong += 1;
    if (wrong != 0) {
        fprintf(stderr, "bridge exports probe failed: %d\n", wrong);
        return 1;
    }
    printf("DESKTOP_AX_BRIDGE_EXPORTS_OK bridge=%d\n", bridge);
    return 0;
}
