/* Run a real Veyra JSX TextInput while isolating clipboard and modifier state. */
#define main clipboard_adapter_only_main
#include "windows_clipboard_probe.c"
#undef main

static volatile LONG fake_ctrl;
static SHORT WINAPI fake_GetKeyState(int key) {
    return InterlockedCompareExchange(&fake_ctrl, 0, 0)
        && (key == VK_CONTROL || key == VK_LCONTROL) ? (SHORT)0x8000 : 0;
}
static SHORT WINAPI fake_GetAsyncKeyState(int key) { return fake_GetKeyState(key); }
static BOOL WINAPI fake_GetKeyboardState(PBYTE keys) {
    memset(keys, 0, 256);
    if (InterlockedCompareExchange(&fake_ctrl, 0, 0)) {
        keys[VK_CONTROL] = 0x80;
        keys[VK_LCONTROL] = 0x80;
    }
    return TRUE;
}
static int isolate_modifiers(HMODULE module) {
    unsigned char *base = (unsigned char *)module;
    IMAGE_DOS_HEADER *dos = (IMAGE_DOS_HEADER *)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    IMAGE_NT_HEADERS64 *nt = (IMAGE_NT_HEADERS64 *)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return 0;
    DWORD offset = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!offset) return 0;
    FARPROC replacements[3];
    SHORT (WINAPI *key_fn)(int) = fake_GetKeyState;
    SHORT (WINAPI *async_fn)(int) = fake_GetAsyncKeyState;
    BOOL (WINAPI *keyboard_fn)(PBYTE) = fake_GetKeyboardState;
    _Static_assert(sizeof(FARPROC) == sizeof(key_fn), "incompatible function pointers");
    memcpy(&replacements[0], &key_fn, sizeof(key_fn));
    memcpy(&replacements[1], &async_fn, sizeof(async_fn));
    memcpy(&replacements[2], &keyboard_fn, sizeof(keyboard_fn));
    const char *names[3] = {"GetKeyState", "GetAsyncKeyState", "GetKeyboardState"};
    unsigned mask = 0;
    IMAGE_IMPORT_DESCRIPTOR *descriptor = (IMAGE_IMPORT_DESCRIPTOR *)(base + offset);
    for (; descriptor->Name; descriptor++) {
        if (!descriptor->OriginalFirstThunk || !descriptor->FirstThunk) continue;
        IMAGE_THUNK_DATA64 *names_thunk = (IMAGE_THUNK_DATA64 *)(base + descriptor->OriginalFirstThunk);
        IMAGE_THUNK_DATA64 *table = (IMAGE_THUNK_DATA64 *)(base + descriptor->FirstThunk);
        for (; names_thunk->u1.AddressOfData; names_thunk++, table++) {
            if (IMAGE_SNAP_BY_ORDINAL64(names_thunk->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *import = (IMAGE_IMPORT_BY_NAME *)(base + names_thunk->u1.AddressOfData);
            for (unsigned i = 0; i < 3; i++) {
                if (strcmp((const char *)import->Name, names[i])) continue;
                DWORD old = 0, ignored = 0;
                if (!VirtualProtect(&table->u1.Function, sizeof(table->u1.Function), PAGE_READWRITE, &old)) return 0;
                memcpy(&table->u1.Function, &replacements[i], sizeof(replacements[i]));
                if (!VirtualProtect(&table->u1.Function, sizeof(table->u1.Function), old, &ignored)) return 0;
                mask |= 1u << i;
            }
        }
    }
    return mask == 7;
}
static BOOL post_key(HWND window, UINT key) {
    UINT scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC);
    return PostMessageW(window, WM_KEYDOWN, key, (LPARAM)(1u | (scan << 16)))
        && PostMessageW(window, WM_KEYUP, key, (LPARAM)(1u | (scan << 16) | (3u << 30)));
}
static DWORD WINAPI drive_jsx(void *argument) {
    volatile LONG *failure = argument;
    HWND window = NULL;
    int painted = 0;
    for (int i = 0; i < 400; i++) {
        if (!window) EnumWindows(find_window, (LPARAM)&window);
        if (window) {
            HDC dc = GetDC(window);
            if (dc) {
                COLORREF pixel = GetPixel(dc, 10, 90);
                ReleaseDC(window, dc);
                if (pixel == RGB(0x10, 0x15, 0x21)) { painted = 1; break; }
            }
        }
        Sleep(50);
    }
    if (!painted) goto fail;
    RECT rect;
    if (!GetClientRect(window, &rect)) goto fail;
    LPARAM point = MAKELPARAM((WORD)MulDiv(250, rect.right, 320), (WORD)MulDiv(20, rect.bottom, 200));
    if (!PostMessageW(window, WM_MOUSEMOVE, 0, point)
        || !PostMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point)
        || !PostMessageW(window, WM_LBUTTONUP, 0, point)) goto fail;
    InterlockedExchange(&fake_ctrl, 1);
    if (!post_key(window, 'A') || !post_key(window, 'X')) goto fail;
    for (int i = 0; i < 400 && !InterlockedCompareExchange(&fake_publishes, 0, 0); i++) Sleep(50);
    if (!InterlockedCompareExchange(&fake_publishes, 0, 0)) goto fail;
    if (!post_key(window, 'V')) goto fail;
    for (int i = 0; i < 400 && !InterlockedCompareExchange(&fake_reads, 0, 0); i++) Sleep(50);
    if (!InterlockedCompareExchange(&fake_reads, 0, 0)) goto fail;
    InterlockedExchange(&fake_ctrl, 0);
    PostMessageW(window, WM_CLOSE, 0, 0);
    return 0;
fail:
    InterlockedExchange(failure, 1);
    if (window) PostMessageW(window, WM_CLOSE, 0, 0);
    return 1;
}
int main(void) {
    HMODULE ui = LoadLibraryW(L"veyra_ui_native.dll");
    if (!ui) { fprintf(stderr, "UI load failed %lu\n", (unsigned long)GetLastError()); return 1; }
    if (!isolate_clipboard(ui) || !isolate_modifiers(ui)) {
        fprintf(stderr, "isolation failed; Veyra UI was not started\n"); FreeLibrary(ui); return 2;
    }
    HMODULE app = LoadLibraryW(L"app.dll");
    if (!app) { fprintf(stderr, "Veyra app load failed %lu\n", (unsigned long)GetLastError()); FreeLibrary(ui); return 3; }
    int32_t (*run)(void) = NULL; void (*shutdown)(void) = NULL;
    LOAD_PROC(run, app, "clipboard_probe");
    LOAD_PROC(shutdown, app, "veyra_shutdown");
    if (!run || !shutdown) return 4;
    volatile LONG failed = 0;
    HANDLE thread = CreateThread(NULL, 0, drive_jsx, (void *)&failed, 0, NULL);
    if (!thread) return 5;
    int32_t result = run();
    if (WaitForSingleObject(thread, 5000) != WAIT_OBJECT_0) ExitProcess(6);
    CloseHandle(thread);
    shutdown(); FreeLibrary(app);
    if (fake_data) GlobalFree(fake_data);
    FreeLibrary(ui);
    if (result != 1 || failed || fake_opened || fake_invalid_owner
        || !fake_publishes || !fake_reads) {
        fprintf(stderr, "JSX clipboard failed result=%d failed=%ld writes=%ld reads=%ld\n",
                result, (long)failed, (long)fake_publishes, (long)fake_reads);
        return 7;
    }
    puts("VEYRA_WINDOWS_JSX_CLIPBOARD_ISOLATED_OK");
    return 0;
}
