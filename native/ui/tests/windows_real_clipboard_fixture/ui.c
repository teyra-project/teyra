#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

typedef struct { int32_t kind, code; uint64_t key; double x,y,width,height,scale,seconds; const uint8_t *text; size_t text_len; int32_t flags,selection_anchor,selection_focus; } UiEvent;
typedef int32_t (*Callback)(void *,const UiEvent *);
typedef int64_t (*NextWake)(void *);
typedef int32_t (*RunFn)(Callback,void *,const uint8_t *,size_t,int32_t,int32_t,NextWake);
typedef int32_t (*ClearFn)(uint32_t);
typedef int32_t (*WriteFn)(const uint16_t *,size_t);
typedef int32_t (*Receiver)(void *,const uint16_t *,size_t);
typedef int32_t (*ReadFn)(void *,Receiver);
#define LOAD_PROC(target,library,name) do { FARPROC p=GetProcAddress((library),(name)); _Static_assert(sizeof(target)==sizeof(p),"function pointer size"); memcpy(&(target),&p,sizeof(p)); } while(0)
typedef struct { ClearFn clear; WriteFn write; ReadFn read; int frames,phase,failed; } State;
typedef struct { uint16_t units[32]; size_t len; int calls; } Captured;
static int32_t receive(void *context,const uint16_t *units,size_t len) {
    Captured *capture=context;
    if (!capture || len>32 || (len && !units)) return 0;
    memcpy(capture->units,units,len*sizeof(uint16_t)); capture->len=len; capture->calls++; return 1;
}
static int64_t next_wake(void *context) { (void)context; return -1; }
static int32_t event(void *context,const UiEvent *input) {
    State *state=context;
    if (input->kind==1) {
        if (!state->clear(UINT32_C(0xff123456))) return -1;
        if (!state->frames++) { puts("VEYRA_WIN_REAL_UI_READY"); fflush(stdout); }
    }
    if (input->kind==6 && input->code==27) {
        if (state->phase==0) {
            const uint16_t value[]={65,0xd83d,0xde00,66,10,67};
            const uint16_t invalid[]={65,0,66};
            if (!state->write(value,6) || state->write(invalid,3)) goto fail;
            state->phase=1; puts("VEYRA_WIN_REAL_COPY_OK"); fflush(stdout); return 0;
        }
        const uint16_t expected[]={69,120,116,101,114,110,97,108,32,0x2713};
        Captured capture={0};
        if (!state->read(&capture,receive) || capture.calls!=1 || capture.len!=10
            || memcmp(capture.units,expected,sizeof(expected))) goto fail;
        state->phase=2; puts("VEYRA_WIN_REAL_EXTERNAL_PASTE_OK"); fflush(stdout); return 2;
    }
    return 0;
fail:
    state->failed=1; puts("VEYRA_WIN_REAL_UI_FAILED"); fflush(stdout); return 2;
}
int main(void) {
    HMODULE library=LoadLibraryW(L"veyra_ui_native.dll");
    if (!library) { fprintf(stderr,"UI DLL error %lu\n",(unsigned long)GetLastError()); return 1; }
    State state={0}; RunFn run=NULL;
    LOAD_PROC(run,library,"vr_ui_run"); LOAD_PROC(state.clear,library,"vr_ui_clear");
    LOAD_PROC(state.write,library,"vr_ui_clipboard_write"); LOAD_PROC(state.read,library,"vr_ui_clipboard_read");
    if (!run || !state.clear || !state.write || !state.read) return 2;
    const uint8_t title[]="Veyra real clipboard probe";
    int32_t result=run(event,&state,title,sizeof(title)-1,200,100,next_wake);
    FreeLibrary(library);
    if (result || state.failed || state.phase!=2) { fprintf(stderr,"UI failed result=%d phase=%d\n",result,state.phase); return 3; }
    return 0;
}
