#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>
static int trigger(void) {
    HWND window=FindWindowW(NULL,L"Veyra real clipboard probe");
    if (!window) { fprintf(stderr,"window not found\n"); return 1; }
    UINT scan=MapVirtualKeyW(VK_ESCAPE,MAPVK_VK_TO_VSC);
    if (!PostMessageW(window,WM_KEYDOWN,VK_ESCAPE,(LPARAM)(1u|(scan<<16))) ||
        !PostMessageW(window,WM_KEYUP,VK_ESCAPE,(LPARAM)(1u|(scan<<16)|(3u<<30)))) return 2;
    puts("PEER_TRIGGER_OK"); return 0;
}
static int read_clipboard(void) {
    const uint16_t expected[]={65,0xd83d,0xde00,66,13,10,67,0};
    if (!OpenClipboard(NULL)) { fprintf(stderr,"open %lu\n",(unsigned long)GetLastError()); return 1; }
    HANDLE handle=GetClipboardData(CF_UNICODETEXT); if (!handle) { CloseClipboard(); return 2; }
    SIZE_T size=GlobalSize(handle); const void *p=GlobalLock(handle);
    int ok=p && size>=sizeof(expected) && !memcmp(p,expected,sizeof(expected));
    if (p) GlobalUnlock(handle);
    CloseClipboard();
    if (!ok) return 3;
    puts("VEYRA_WIN_PEER_RECEIVED_CRLF_UTF16_OK"); return 0;
}
static int write_clipboard(void) {
    const uint16_t text[]={69,120,116,101,114,110,97,108,32,0x2713,0};
    HWND owner=CreateWindowExW(0,L"STATIC",L"peer",0,0,0,1,1,NULL,NULL,GetModuleHandleW(NULL),NULL);
    if (!owner || !OpenClipboard(owner)) return 1;
    if (!EmptyClipboard()) { CloseClipboard(); return 2; }
    HGLOBAL handle=GlobalAlloc(GMEM_MOVEABLE,sizeof(text));
    if (!handle) { CloseClipboard(); return 3; }
    void *p=GlobalLock(handle); if (!p) { GlobalFree(handle); CloseClipboard(); return 4; }
    memcpy(p,text,sizeof(text)); GlobalUnlock(handle);
    if (!SetClipboardData(CF_UNICODETEXT,handle)) { GlobalFree(handle); CloseClipboard(); return 5; }
    CloseClipboard(); puts("VEYRA_WIN_PEER_EXTERNAL_OWNER_READY"); fflush(stdout); Sleep(120000); DestroyWindow(owner); return 0;
}
int main(int argc,char **argv) {
    if (argc!=2) return 1;
    if (!strcmp(argv[1],"trigger")) return trigger();
    if (!strcmp(argv[1],"read")) return read_clipboard();
    if (!strcmp(argv[1],"write")) return write_clipboard();
    return 1;
}
