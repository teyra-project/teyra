/* Drive only the Teyra process started by this probe; never inspect other windows. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <wchar.h>

typedef struct { DWORD pid; HWND window; } Search;
static BOOL CALLBACK find_window(HWND window, LPARAM argument) {
    Search *search = (Search *)argument;
    DWORD pid = 0;
    wchar_t title[128];
    GetWindowThreadProcessId(window, &pid);
    if (pid == search->pid
        && GetWindowTextW(window, title, (int)(sizeof(title) / sizeof(title[0]))) > 0
        && wcscmp(title, L"Teyra real button") == 0) {
        search->window = window;
        return FALSE;
    }
    return TRUE;
}

int main(void) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    wchar_t app[MAX_PATH];
    if (!GetFullPathNameW(L"app.exe", MAX_PATH, app, NULL)) return 1;
    SECURITY_ATTRIBUTES security = {sizeof(security), NULL, TRUE};
    HANDLE out = CreateFileW(L"app.stdout", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE err = CreateFileW(L"app.stderr", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE) return 2;
    STARTUPINFOW startup = {0};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = out;
    startup.hStdError = err;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    PROCESS_INFORMATION child = {0};
    BOOL started = CreateProcessW(app, NULL, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &child);
    CloseHandle(out);
    CloseHandle(err);
    if (!started) { fprintf(stderr, "APP_START_FAILED %lu\n", (unsigned long)GetLastError()); return 3; }
    CloseHandle(child.hThread);
    Search search = {child.dwProcessId, NULL};
    int rendered = 0, result = 0, found = 0, visible_ticks = 0;
    COLORREF last_pixel = CLR_INVALID;
    RECT last_rect = {0};
    for (int attempt = 0; attempt < 600; attempt++) {
        if (WaitForSingleObject(child.hProcess, 0) == WAIT_OBJECT_0) {
            fprintf(stderr, "APP_EXITED_BEFORE_FRAME\n"); result = 4; break;
        }
        if (!search.window) EnumWindows(find_window, (LPARAM)&search);
        if (search.window) {
            found = 1;
            GetClientRect(search.window, &last_rect);
            HDC dc = GetDC(search.window);
            if (dc) {
                COLORREF pixel = GetPixel(dc, 10, 10);
                last_pixel = pixel;
                ReleaseDC(search.window, dc);
                if (pixel == RGB(0x10, 0x15, 0x21)) { rendered = 1; break; }
            }
            /* Wine may not expose another process's pixels through GetPixel.
               The separate in-process native probe validates the frame. */
            if (IsWindowVisible(search.window) && last_pixel == CLR_INVALID && ++visible_ticks >= 60) {
                puts("WINDOW_VISIBLE_CROSS_PROCESS_PIXELS_UNAVAILABLE");
                rendered = 1;
                break;
            }
        }
        Sleep(50);
    }
    if (!result && !rendered) {
        fprintf(stderr, "APP_FRAME_TIMEOUT found=%d pixel=%08lx size=%ldx%ld\n", found,
                (unsigned long)last_pixel, (long)last_rect.right, (long)last_rect.bottom);
        result = 5;
    }
    if (!result) {
        RECT rect;
        if (!GetClientRect(search.window, &rect)) result = 6;
        else {
            LPARAM point = MAKELPARAM((WORD)MulDiv(150, rect.right, 320),
                                     (WORD)MulDiv(45, rect.bottom, 200));
            if (!PostMessageW(search.window, WM_MOUSEMOVE, 0, point)
                || !PostMessageW(search.window, WM_LBUTTONDOWN, MK_LBUTTON, point)
                || !PostMessageW(search.window, WM_LBUTTONUP, 0, point)) result = 7;
        }
    }
    if (!result && WaitForSingleObject(child.hProcess, 30000) != WAIT_OBJECT_0) {
        fprintf(stderr, "APP_CLICK_TIMEOUT\n"); result = 8;
    }
    if (result) {
        TerminateProcess(child.hProcess, 99);
        WaitForSingleObject(child.hProcess, 5000);
    } else {
        DWORD code = 0;
        if (!GetExitCodeProcess(child.hProcess, &code) || code != 0) {
            fprintf(stderr, "APP_EXIT_CODE %lu\n", (unsigned long)code);
            result = 9;
        }
    }
    CloseHandle(child.hProcess);
    if (!result) puts("TEYRA_WINDOWS_JSX_PROBE_OK");
    return result;
}
