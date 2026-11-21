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
    if (ui_ime_candidate_rect(0, 0, 1, 1, 0, 0, 300, 200, 400, 80, 4, candidate) != 0) wrong += 1;
    if (wrong != 0) {
        fprintf(stderr, "bridge exports probe failed: %d\n", wrong);
        return 1;
    }
    printf("DESKTOP_AX_BRIDGE_EXPORTS_OK bridge=%d\n", bridge);
    return 0;
}
