#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern uint32_t ui_platform_abi_version(void);
extern int32_t ui_platform_backend(void);
extern int32_t ui_platform_driver(char *target, uint64_t capacity);
extern uint32_t vr_ui_abi_version(void);
extern uint32_t ui_semantics_abi_version(void);
extern uint32_t ui_ax_abi_version(void);
extern int32_t ui_ax_count(void);
extern int32_t vr_ui_semantics_active(void);

int main(void) {
    char driver[64];
    memset(driver, 0, sizeof(driver));
    const int32_t backend = ui_platform_backend();
    const int32_t length = ui_platform_driver(driver, sizeof(driver));
    if (vr_ui_abi_version() != 5 || ui_platform_abi_version() != 1 ||
        ui_semantics_abi_version() != 1 || ui_ax_abi_version() != 1) {
        fprintf(stderr, "desktop platform ABI mismatch\n");
        return 1;
    }
    if (backend < 0 || backend > 4 || length < 0 || (uint64_t)length >= sizeof(driver)) {
        fprintf(stderr, "desktop platform values are invalid\n");
        return 1;
    }
    if (ui_ax_count() != -1 || vr_ui_semantics_active() != -1) {
        fprintf(stderr, "desktop accessibility reported a window without a context\n");
        return 1;
    }
    printf("DESKTOP_PLATFORM_ABI_OK backend=%d driver=%.*s\n", backend, length, driver);
    return 0;
}
