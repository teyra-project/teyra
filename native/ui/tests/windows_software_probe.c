/* Window/pixel/input probe for the experimental Windows software surface.
   It injects events only into a window owned by this process. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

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
typedef int32_t (*RunFn)(Callback, void *, const uint8_t *, size_t, int32_t, int32_t, NextWake);
typedef int32_t (*ClearFn)(uint32_t);
typedef int32_t (*RectFn)(double, double, double, double, double, uint32_t);
typedef int32_t (*ButtonFn)(uint64_t, const uint8_t *, size_t, double, double, double, double);
typedef int32_t (*TextFn)(const uint8_t *, size_t, double, double, double, double, uint32_t);

/* Win32 returns FARPROC for all exported procedures. Preserve its pointer
   representation without an incompatible function-type cast. */
#define LOAD_PROC(target, library, name) do { \
    FARPROC address = GetProcAddress((library), (name)); \
    _Static_assert(sizeof(target) == sizeof(address), "incompatible Windows function pointers"); \
    memcpy(&(target), &address, sizeof(address)); \
} while (0)

typedef struct {
    volatile LONG frames, clicks, done, driver_error;
    ClearFn clear;
    RectFn rect;
    ButtonFn button;
    TextFn text;
} State;

static LONG load_counter(volatile LONG *value) {
    return InterlockedCompareExchange(value, 0, 0);
}

static BOOL CALLBACK find_own_window(HWND window, LPARAM value) {
    HWND *result = (HWND *)value;
    DWORD process = 0;
    wchar_t title[128];
    GetWindowThreadProcessId(window, &process);
    if (process == GetCurrentProcessId()
        && GetWindowTextW(window, title, (int)(sizeof(title) / sizeof(title[0]))) > 0
        && wcscmp(title, L"Veyra Windows Software Probe") == 0) {
        *result = window;
        return FALSE;
    }
    return TRUE;
}

static DWORD WINAPI drive_window(void *context) {
    State *state = context;
    HWND window = NULL;
    int x = 0, y = 0;
    for (int attempt = 0; attempt < 400 && !load_counter(&state->done); attempt++) {
        if (!window) EnumWindows(find_own_window, (LPARAM)&window);
        if (window) {
            RECT rect;
            if (GetClientRect(window, &rect) && rect.right > 0 && rect.bottom > 0) {
                int width = rect.right, height = rect.bottom;
                x = MulDiv(20, width, 160);
                y = MulDiv(20, height, 100);
                HDC dc = GetDC(window);
                if (dc) {
                    COLORREF red = GetPixel(dc, x, y);
                    COLORREF background = GetPixel(dc, MulDiv(80, width, 160), y);
                    int text_visible = 0;
                    if (red == RGB(255, 0, 0) && background == RGB(0x12, 0x34, 0x56)) {
                        for (int py = MulDiv(65, height, 100);
                             py < MulDiv(96, height, 100) && !text_visible; py++) {
                            for (int px = MulDiv(60, width, 160); px < MulDiv(150, width, 160); px++) {
                                COLORREF pixel = GetPixel(dc, px, py);
                                if (pixel != CLR_INVALID && pixel != background) {
                                    text_visible = 1;
                                    break;
                                }
                            }
                        }
                    }
                    ReleaseDC(window, dc);
                    if (text_visible) break;
                }
            }
        }
        Sleep(50);
        if (attempt == 399) {
            fprintf(stderr, "WINDOW_PIXELS_TIMEOUT\n");
            InterlockedExchange(&state->driver_error, 1);
            if (window) PostMessageW(window, WM_CLOSE, 0, 0);
            return 1;
        }
    }
    if (load_counter(&state->done)) return 0;
    printf("WINDOW_PIXELS_OK\n");
    fflush(stdout);
    LPARAM point = MAKELPARAM((WORD)x, (WORD)y);
    if (!PostMessageW(window, WM_MOUSEMOVE, 0, point)
        || !PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point)
        || !PostMessageW(window, WM_LBUTTONUP, 0, point)) {
        InterlockedExchange(&state->driver_error, 1);
        PostMessageW(window, WM_CLOSE, 0, 0);
        return 1;
    }
    for (int attempt = 0; attempt < 200 && !load_counter(&state->done); attempt++) {
        if (load_counter(&state->clicks) == 1) break;
        Sleep(50);
        if (attempt == 199) {
            fprintf(stderr, "WINDOW_BUTTON_TIMEOUT\n");
            InterlockedExchange(&state->driver_error, 1);
            PostMessageW(window, WM_CLOSE, 0, 0);
            return 1;
        }
    }
    if (load_counter(&state->done)) return 0;
    UINT scan = MapVirtualKeyW(VK_ESCAPE, MAPVK_VK_TO_VSC);
    if (!PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, (LPARAM)(1u | (scan << 16)))) {
        InterlockedExchange(&state->driver_error, 1);
        PostMessageW(window, WM_CLOSE, 0, 0);
        return 1;
    }
    return 0;
}

static int64_t next_wake(void *context) { (void)context; return -1; }
static int32_t event(void *context, const UiEvent *input) {
    State *state = context;
    if (input->kind == 1) {
        static const uint8_t label[] = "Test button";
        static const uint8_t text[] = {'V','e','y','r','a',' ',0xce,0xa9};
        if (!state->clear(UINT32_C(0xff123456))
            || !state->rect(5, 5, 40, 40, 0, UINT32_C(0xffff0000))
            || !state->button(42, label, sizeof(label) - 1, 5, 5, 40, 40)
            || !state->text(text, sizeof(text), 60, 65, 90, 16, UINT32_C(0xffffffff))) return -1;
        InterlockedIncrement(&state->frames);
    }
    if (input->kind == 13 && input->key == 42) InterlockedIncrement(&state->clicks);
    if (input->kind == 6 && input->code == 27) return 2;
    return 0;
}

int main(void) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    wchar_t dll_path[32768];
    DWORD length = GetModuleFileNameW(NULL, dll_path, (DWORD)(sizeof(dll_path) / sizeof(dll_path[0])));
    if (!length || length >= sizeof(dll_path) / sizeof(dll_path[0])) return 1;
    wchar_t *slash = wcsrchr(dll_path, L'\\');
    if (!slash) return 1;
    static const wchar_t dll_name[] = L"veyra_ui_native.dll";
    size_t prefix = (size_t)(slash - dll_path + 1);
    if (prefix + sizeof(dll_name) / sizeof(dll_name[0]) > sizeof(dll_path) / sizeof(dll_path[0])) return 1;
    wmemcpy(dll_path + prefix, dll_name, sizeof(dll_name) / sizeof(dll_name[0]));
    HMODULE library = LoadLibraryW(dll_path);
    if (!library) { fprintf(stderr, "LOAD_LIBRARY_FAILED %lu\n", (unsigned long)GetLastError()); return 1; }
    RunFn run = NULL;
    State state = {0};
    LOAD_PROC(run, library, "vr_ui_run");
    LOAD_PROC(state.clear, library, "vr_ui_clear");
    LOAD_PROC(state.rect, library, "vr_ui_rect");
    LOAD_PROC(state.button, library, "vr_ui_button");
    LOAD_PROC(state.text, library, "vr_ui_text");
    if (!run || !state.clear || !state.rect || !state.button || !state.text) { FreeLibrary(library); return 1; }
    HANDLE driver = CreateThread(NULL, 0, drive_window, &state, 0, NULL);
    if (!driver) { FreeLibrary(library); return 1; }
    static const uint8_t title[] = "Veyra Windows Software Probe";
    int32_t status = run(event, &state, title, sizeof(title) - 1, 160, 100, next_wake);
    InterlockedExchange(&state.done, 1);
    DWORD wait = WaitForSingleObject(driver, 5000);
    if (wait != WAIT_OBJECT_0) {
        fprintf(stderr, "WINDOW_DRIVER_JOIN_FAILED %lu\n", (unsigned long)wait);
        ExitProcess(1);
    }
    CloseHandle(driver);
    FreeLibrary(library);
    if (status != 0 || load_counter(&state.frames) == 0
        || load_counter(&state.clicks) != 1 || load_counter(&state.driver_error)) {
        fprintf(stderr, "WINDOW_PROBE_FAILED %d %ld %ld %ld\n", status,
                (long)load_counter(&state.frames), (long)load_counter(&state.clicks),
                (long)load_counter(&state.driver_error));
        return 1;
    }
    puts("VEYRA_WINDOWS_SOFTWARE_UI_OK");
    return 0;
}
