/* Test the Windows clipboard adapter against an in-process fake. The DLL's
   clipboard imports are replaced before any UI runs, so this probe never
   opens or modifies the user's system clipboard. */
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
typedef int32_t (*WriteFn)(const uint16_t *, size_t);
typedef int32_t (*Receiver)(void *, const uint16_t *, size_t);
typedef int32_t (*ReadFn)(void *, Receiver);
#define LOAD_PROC(target, library, name) do { \
    FARPROC address = GetProcAddress((library), (name)); \
    _Static_assert(sizeof(target) == sizeof(address), "incompatible Windows function pointers"); \
    memcpy(&(target), &address, sizeof(address)); \
} while (0)

static HANDLE fake_data;
static int fake_opened, fake_calls, fake_invalid_owner;
static volatile LONG fake_publishes, fake_reads;
static BOOL WINAPI fake_OpenClipboard(HWND window) {
    fake_calls++;
    if (!window || !IsWindow(window)) { fake_invalid_owner = 1; return FALSE; }
    if (fake_opened) return FALSE;
    fake_opened = 1;
    return TRUE;
}
static BOOL WINAPI fake_CloseClipboard(void) {
    fake_calls++;
    if (!fake_opened) return FALSE;
    fake_opened = 0;
    return TRUE;
}
static BOOL WINAPI fake_EmptyClipboard(void) {
    fake_calls++;
    if (!fake_opened) return FALSE;
    if (fake_data) GlobalFree(fake_data);
    fake_data = NULL;
    return TRUE;
}
static HANDLE WINAPI fake_SetClipboardData(UINT format, HANDLE handle) {
    fake_calls++;
    if (!fake_opened || format != CF_UNICODETEXT || !handle) return NULL;
    fake_data = handle;
    InterlockedIncrement(&fake_publishes);
    return handle;
}
static HANDLE WINAPI fake_GetClipboardData(UINT format) {
    fake_calls++;
    if (fake_opened && format == CF_UNICODETEXT && fake_data) InterlockedIncrement(&fake_reads);
    return fake_opened && format == CF_UNICODETEXT ? fake_data : NULL;
}

static int isolate_clipboard(HMODULE module) {
    unsigned char *base = (unsigned char *)module;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    DWORD offset = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!offset) return 0;
    FARPROC replacements[5];
    BOOL (WINAPI *open_fn)(HWND) = fake_OpenClipboard;
    BOOL (WINAPI *close_fn)(void) = fake_CloseClipboard;
    BOOL (WINAPI *empty_fn)(void) = fake_EmptyClipboard;
    HANDLE (WINAPI *set_fn)(UINT, HANDLE) = fake_SetClipboardData;
    HANDLE (WINAPI *get_fn)(UINT) = fake_GetClipboardData;
    _Static_assert(sizeof(FARPROC) == sizeof(open_fn), "incompatible function pointers");
    memcpy(&replacements[0], &open_fn, sizeof(open_fn));
    memcpy(&replacements[1], &close_fn, sizeof(close_fn));
    memcpy(&replacements[2], &empty_fn, sizeof(empty_fn));
    memcpy(&replacements[3], &set_fn, sizeof(set_fn));
    memcpy(&replacements[4], &get_fn, sizeof(get_fn));
    const char *names[5] = {"OpenClipboard", "CloseClipboard", "EmptyClipboard", "SetClipboardData", "GetClipboardData"};
    unsigned mask = 0;
    IMAGE_IMPORT_DESCRIPTOR *descriptor = (IMAGE_IMPORT_DESCRIPTOR *)(base + offset);
    for (; descriptor->Name; descriptor++) {
        if (!descriptor->OriginalFirstThunk || !descriptor->FirstThunk) continue;
        IMAGE_THUNK_DATA64 *names_thunk = (IMAGE_THUNK_DATA64 *)(base + descriptor->OriginalFirstThunk);
        IMAGE_THUNK_DATA64 *table = (IMAGE_THUNK_DATA64 *)(base + descriptor->FirstThunk);
        for (; names_thunk->u1.AddressOfData; names_thunk++, table++) {
            if (IMAGE_SNAP_BY_ORDINAL64(names_thunk->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *import = (IMAGE_IMPORT_BY_NAME *)(base + names_thunk->u1.AddressOfData);
            for (unsigned i = 0; i < 5; i++) {
                if (strcmp((const char *)import->Name, names[i])) continue;
                DWORD old = 0, ignored = 0;
                if (!VirtualProtect(&table->u1.Function, sizeof(table->u1.Function), PAGE_READWRITE, &old)) return 0;
                memcpy(&table->u1.Function, &replacements[i], sizeof(replacements[i]));
                if (!VirtualProtect(&table->u1.Function, sizeof(table->u1.Function), old, &ignored)) return 0;
                mask |= 1u << i;
            }
        }
    }
    return mask == 31;
}

typedef struct {
    ClearFn clear;
    WriteFn write;
    ReadFn read;
    volatile LONG frames, done, failed;
} State;
typedef struct { uint16_t units[16]; size_t len; int calls; } Captured;
static int32_t receive(void *context, const uint16_t *units, size_t len) {
    Captured *capture = context;
    if (!capture || len > 16 || (len && !units)) return 0;
    memcpy(capture->units, units, len * sizeof(uint16_t));
    capture->len = len;
    capture->calls++;
    return 1;
}
static int64_t next_wake(void *context) { (void)context; return -1; }
static int32_t event(void *context, const UiEvent *input) {
    State *state = context;
    if (input->kind == 1) {
        if (!state->clear(UINT32_C(0xff123456))) return -1;
        InterlockedIncrement(&state->frames);
    }
    if (input->kind == 6 && input->code == 27) {
        static const uint16_t input_text[] = {65, 0xd83d, 0xde00, 66, 10, 67};
        static const uint16_t expected[] = {65, 0xd83d, 0xde00, 66, 13, 10, 67};
        static const uint16_t invalid[] = {65, 0, 66};
        static const uint16_t unpaired[] = {0xd800};
        Captured capture = {0};
        if (!state->write(input_text, 6) || !state->read(&capture, receive)
            || capture.calls != 1 || capture.len != 7
            || memcmp(capture.units, expected, sizeof(expected))) goto fail;
        int previous = fake_calls;
        if (state->write(invalid, 3) || state->write(unpaired, 1) || fake_calls != previous) goto fail;
        capture.calls = 0;
        if (!state->read(&capture, receive) || capture.calls != 1 || capture.len != 7
            || memcmp(capture.units, expected, sizeof(expected))) goto fail;
        /* Input received from another app preserves even lone UTF-16 surrogates. */
        HGLOBAL raw = GlobalAlloc(GMEM_MOVEABLE, 4);
        if (!raw) goto fail;
        uint16_t *raw_units = GlobalLock(raw);
        if (!raw_units) { GlobalFree(raw); goto fail; }
        raw_units[0] = 0xd800; raw_units[1] = 0;
        GlobalUnlock(raw);
        GlobalFree(fake_data); fake_data = raw;
        capture.calls = 0;
        if (!state->read(&capture, receive) || capture.calls != 1 || capture.len != 1
            || capture.units[0] != 0xd800) goto fail;
        /* Malformed OS data must not be read past the allocated bytes. */
        HGLOBAL malformed = GlobalAlloc(GMEM_MOVEABLE, 4);
        if (!malformed) goto fail;
        SIZE_T size = GlobalSize(malformed);
        void *ptr = GlobalLock(malformed);
        if (!ptr || size < 4) { if (ptr) GlobalUnlock(malformed); GlobalFree(malformed); goto fail; }
        memset(ptr, 0x41, size);
        GlobalUnlock(malformed);
        GlobalFree(fake_data); fake_data = malformed;
        capture.calls = 0;
        if (state->read(&capture, receive) || capture.calls != 0) goto fail;
        if (fake_opened || fake_invalid_owner) goto fail;
        return 2;
    }
    return 0;
fail:
    InterlockedExchange(&state->failed, 1);
    return 2;
}
static BOOL CALLBACK find_window(HWND window, LPARAM argument) {
    HWND *result = (HWND *)argument;
    DWORD pid = 0; wchar_t title[128];
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId() && GetWindowTextW(window, title, 128) > 0
        && wcscmp(title, L"Veyra isolated clipboard probe") == 0) {
        *result = window; return FALSE;
    }
    return TRUE;
}
static DWORD WINAPI drive(void *argument) {
    State *state = argument; HWND window = NULL;
    for (int i = 0; i < 400; i++) {
        if (InterlockedCompareExchange(&state->done, 0, 0)) return 0;
        EnumWindows(find_window, (LPARAM)&window);
        if (window && InterlockedCompareExchange(&state->frames, 0, 0) > 0) {
            UINT scan = MapVirtualKeyW(VK_ESCAPE, MAPVK_VK_TO_VSC);
            if (PostMessageW(window, WM_KEYDOWN, VK_ESCAPE, (LPARAM)(1u | (scan << 16)))) return 0;
            break;
        }
        Sleep(50);
    }
    InterlockedExchange(&state->failed, 1);
    if (window) PostMessageW(window, WM_CLOSE, 0, 0);
    return 1;
}
int main(void) {
    HMODULE library = LoadLibraryW(L"veyra_ui_native.dll");
    if (!library) { fprintf(stderr, "DLL load failed: %lu\n", (unsigned long)GetLastError()); return 1; }
    if (!isolate_clipboard(library)) { fprintf(stderr, "clipboard isolation failed; UI not started\n"); FreeLibrary(library); return 2; }
    State state = {0}; RunFn run = NULL;
    LOAD_PROC(run, library, "vr_ui_run");
    LOAD_PROC(state.clear, library, "vr_ui_clear");
    LOAD_PROC(state.write, library, "vr_ui_clipboard_write");
    LOAD_PROC(state.read, library, "vr_ui_clipboard_read");
    if (!run || !state.clear || !state.write || !state.read) return 3;
    Captured capture = {0};
    if (state.write(NULL, 0) || state.read(&capture, receive) || fake_calls) return 4;
    HANDLE thread = CreateThread(NULL, 0, drive, &state, 0, NULL);
    if (!thread) return 5;
    static const uint8_t title[] = "Veyra isolated clipboard probe";
    int32_t result = run(event, &state, title, sizeof(title) - 1, 160, 100, next_wake);
    InterlockedExchange(&state.done, 1);
    DWORD wait = WaitForSingleObject(thread, 5000);
    if (wait != WAIT_OBJECT_0) ExitProcess(6);
    CloseHandle(thread);
    if (fake_data) GlobalFree(fake_data);
    FreeLibrary(library);
    if (result || state.failed || state.frames == 0 || fake_opened || fake_invalid_owner) return 7;
    puts("VEYRA_WINDOWS_ISOLATED_CLIPBOARD_OK");
    return 0;
}
