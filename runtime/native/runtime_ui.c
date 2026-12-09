/* Synchronous native UI service. The language callback and Event are borrowed
   only while vr_ui_runtime_run is active; no stack address escapes the call. */
#ifndef _WIN32
#include <dlfcn.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

/* Display bridges replace isolated UTF-16 surrogates without modifying the
   original Teyra string. File and FFI encoders remain explicitly strict. */
static unsigned char *ui_encode_text(const VStr *s,size_t *len) {
    if(s->len>(SIZE_MAX-1)/3)vr_fail(4);
    unsigned char *bytes=allocate(s->len*3+1,1);size_t n=0;
    for(size_t i=0;i<s->len;i++){
        uint32_t cp=s->data[i];
        if(cp>=0xD800&&cp<=0xDBFF&&i+1<s->len&&s->data[i+1]>=0xDC00&&s->data[i+1]<=0xDFFF)
            cp=0x10000+((cp-0xD800)<<10)+(s->data[++i]-0xDC00);
        else if(cp>=0xD800&&cp<=0xDFFF)cp=0xFFFD;
        if(cp<0x80)bytes[n++]=(unsigned char)cp;
        else if(cp<0x800){bytes[n++]=(unsigned char)(0xC0|(cp>>6));bytes[n++]=(unsigned char)(0x80|(cp&63));}
        else if(cp<0x10000){bytes[n++]=(unsigned char)(0xE0|(cp>>12));bytes[n++]=(unsigned char)(0x80|((cp>>6)&63));bytes[n++]=(unsigned char)(0x80|(cp&63));}
        else{bytes[n++]=(unsigned char)(0xF0|(cp>>18));bytes[n++]=(unsigned char)(0x80|((cp>>12)&63));bytes[n++]=(unsigned char)(0x80|((cp>>6)&63));bytes[n++]=(unsigned char)(0x80|(cp&63));}
    }
    bytes[n]=0;*len=n;return bytes;
}
/* Accessibility range snapshots must round-trip without replacing surrogates. */
static int ui_text_is_lossless(const VStr *s) {
    for(size_t i=0;i<s->len;i++){
        uint16_t unit=s->data[i];
        if(unit>=0xD800&&unit<=0xDBFF){
            if(i+1>=s->len||s->data[i+1]<0xDC00||s->data[i+1]>0xDFFF)return 0;
            i++;
        }else if(unit>=0xDC00&&unit<=0xDFFF)return 0;
    }
    return 1;
}
typedef struct {
    int32_t kind,code;
    uint64_t key;
    double x,y,width,height,scale,seconds;
    const unsigned char *text;
    size_t text_len;
    int32_t flags,selection_anchor,selection_focus;
} VUiEvent;
typedef int32_t (*VUiCallback)(void *,const VUiEvent *);
typedef int64_t (*VUiNextWake)(void *);
typedef int32_t (*VUiRun)(VUiCallback,void *,const unsigned char *,size_t,int32_t,int32_t,VUiNextWake);
typedef int32_t (*VUiClear)(uint32_t);
typedef int32_t (*VUiRect)(double,double,double,double,double,uint32_t);
typedef int32_t (*VUiText)(const unsigned char *,size_t,double,double,double,double,uint32_t);
typedef double (*VUiMeasure)(const unsigned char *,size_t,double,double,uint32_t);
typedef int32_t (*VUiSemanticActive)(void);
typedef int32_t (*VUiSemanticText)(uint64_t,const unsigned char *,size_t,double,double,double,double);
typedef int32_t (*VUiButton)(uint64_t,const unsigned char *,size_t,double,double,double,double);
typedef int32_t (*VUiCheckbox)(uint64_t,const unsigned char *,size_t,int32_t,double,double,double,double);
typedef uint32_t (*VUiApi6Version)(void);
typedef int32_t (*VUiAccessibleInput)(uint64_t,const unsigned char *,size_t,const int32_t *,size_t,int32_t,int32_t);
typedef int32_t (*VUiInputLayout)(uint64_t,double,double,double,double,uint32_t);
typedef int32_t (*VUiInputHit)(uint64_t,const unsigned char *,size_t,double,double);
typedef int32_t (*VUiSelection)(const unsigned char *,size_t,double,double,double,double,uint32_t,uint32_t,int32_t,int32_t);
typedef int32_t (*VUiCaret)(const unsigned char *,size_t,double,double,uint32_t,int32_t,int32_t,int32_t,double *);
typedef int32_t (*VUiInput)(uint64_t,const unsigned char *,size_t,const unsigned char *,size_t,double,double,double,double,double,double,double);
typedef int32_t (*VUiButtonFocused)(uint64_t);
typedef int32_t (*VUiRequestRedraw)(void);
typedef int32_t (*VUiClipboardReceiver)(void *,const uint16_t *,size_t);
typedef int32_t (*VUiClipboardRead)(void *,VUiClipboardReceiver);
typedef int32_t (*VUiClipboardWrite)(const uint16_t *,size_t);
typedef int32_t (*VUiAdapter)(void *,const void *);
typedef uint32_t (*VUiAbiVersion)(void);
/* Optional drawing capabilities beside ABI 5; a missing symbol makes the call fail. */
typedef int32_t (*VUiClipPush)(double,double,double,double);
typedef int32_t (*VUiClipPop)(void);
typedef int32_t (*VUiStrokeRect)(double,double,double,double,double,double,uint32_t);
typedef int32_t (*VUiLine)(double,double,double,double,double,uint32_t);
typedef int32_t (*VUiPath)(const unsigned char *,size_t,double,double,double,uint32_t,uint32_t,double);
typedef int32_t (*VUiTextStyle)(const unsigned char *,size_t,double,double,double,double,uint32_t,int32_t,int32_t);
typedef double (*VUiMeasureStyle)(const unsigned char *,size_t,double,double,int32_t,int32_t);
typedef double (*VUiTextWidth)(const unsigned char *,size_t,double,int32_t);
typedef int32_t (*VUiTextSpans)(const unsigned char *const *,const size_t *,const uint32_t *,const int32_t *,size_t,double,double,double,double,int32_t);
typedef double (*VUiMeasureSpans)(const unsigned char *const *,const size_t *,const int32_t *,size_t,double,double,int32_t);
typedef int32_t (*VUiCaptureTab)(uint64_t);
static void *ui_library;
static int ui_incompatible;
static VUiRun ui_run;
static VUiClear ui_clear;
static VUiRect ui_rect;
static VUiText ui_text;
static VUiMeasure ui_measure;
static VUiSemanticActive ui_semantic_active;
static VUiSemanticText ui_semantic_text;
static VUiButton ui_button;
static VUiCheckbox ui_checkbox;
static VUiInput ui_input;
static VUiCaret ui_caret;
static VUiSelection ui_selection;
static VUiInputLayout ui_input_layout;
static VUiInputHit ui_input_hit;
static VUiAccessibleInput ui_accessible_input;
static VUiButtonFocused ui_button_focused;
static VUiRequestRedraw ui_request_redraw;
static VUiClipboardRead ui_clipboard_read;
static VUiClipboardWrite ui_clipboard_write;
static VUiClipPush ui_clip_push;
static VUiClipPop ui_clip_pop;
static VUiStrokeRect ui_stroke_rect;
static VUiLine ui_line;
static VUiPath ui_path;
static VUiTextStyle ui_text_style;
static VUiMeasureStyle ui_measure_style;
static VUiTextWidth ui_text_width;
static VUiTextSpans ui_text_spans;
static VUiMeasureSpans ui_measure_spans;
static VUiCaptureTab ui_capture_tab;
static void ui_close(void) {
    if(!ui_library)return;
#ifdef _WIN32
    FreeLibrary((HMODULE)ui_library);
#else
    dlclose(ui_library);
#endif
    ui_clip_push=NULL;ui_clip_pop=NULL;ui_stroke_rect=NULL;ui_line=NULL;ui_path=NULL;ui_text_style=NULL;ui_measure_style=NULL;ui_text_width=NULL;ui_text_spans=NULL;ui_measure_spans=NULL;ui_capture_tab=NULL;
    ui_library=NULL;ui_run=NULL;ui_clear=NULL;ui_rect=NULL;ui_text=NULL;ui_measure=NULL;ui_semantic_active=NULL;ui_semantic_text=NULL;ui_button=NULL;ui_checkbox=NULL;ui_input=NULL;ui_caret=NULL;ui_selection=NULL;ui_input_layout=NULL;ui_input_hit=NULL;ui_accessible_input=NULL;ui_button_focused=NULL;ui_request_redraw=NULL;ui_clipboard_read=NULL;ui_clipboard_write=NULL;
}
static void *ui_symbol(void *library,const char *name) {
#ifdef _WIN32
    FARPROC proc=GetProcAddress((HMODULE)library,name);void *symbol=NULL;
    _Static_assert(sizeof(proc)==sizeof(symbol),"native function pointer size differs");memcpy(&symbol,&proc,sizeof(symbol));return symbol;
#else
    return dlsym(library,name);
#endif
}
/* An application may ship the service beside its executable. Never search the
   current working directory or a global library path for an implicit service. */
static void *ui_open_beside_executable(void) {
#ifdef _WIN32
    DWORD capacity=512;wchar_t *path=NULL;
    for(;;){
        path=allocate(capacity,sizeof(wchar_t));DWORD length=GetModuleFileNameW(NULL,path,capacity);
        if(!length){free(path);return NULL;}
        if(length<capacity)break;
        free(path);path=NULL;if(capacity>=32768)return NULL;capacity*=2;
    }
    wchar_t *last=NULL;for(wchar_t *p=path;*p;p++)if(*p==L'\\'||*p==L'/')last=p;
    if(!last){free(path);return NULL;}
    static const wchar_t name[]=L"teyra_ui_native.dll";size_t prefix=(size_t)(last-path)+1;
    wchar_t *bundle=allocate(prefix+sizeof(name)/sizeof(*name),sizeof(wchar_t));
    memcpy(bundle,path,prefix*sizeof(wchar_t));memcpy(bundle+prefix,name,sizeof(name));free(path);
    void *library=(void *)LoadLibraryExW(bundle,NULL,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);free(bundle);return library;
#else
    size_t capacity=1024;char *path=NULL;
#ifdef __APPLE__
    uint32_t length=(uint32_t)capacity;path=allocate(capacity,1);
    if(_NSGetExecutablePath(path,&length)!=0){
        free(path);if(!length||length>1048576)return NULL;path=allocate(length,1);
        if(_NSGetExecutablePath(path,&length)!=0){free(path);return NULL;}
    }
#else
    for(;;){
        path=allocate(capacity,1);ssize_t length=readlink("/proc/self/exe",path,capacity-1);
        if(length<0){free(path);return NULL;}
        if((size_t)length<capacity-1){path[length]='\0';break;}
        free(path);path=NULL;if(capacity>=1048576)return NULL;capacity*=2;
    }
#endif
    char *last=strrchr(path,'/');if(!last){free(path);return NULL;}
#ifdef __APPLE__
    static const char name[]="libteyra_ui_native.dylib";
#else
    static const char name[]="libteyra_ui_native.so";
#endif
    size_t prefix=(size_t)(last-path)+1;char *bundle=allocate(prefix+sizeof(name),1);
    memcpy(bundle,path,prefix);memcpy(bundle+prefix,name,sizeof(name));free(path);
    void *library=dlopen(bundle,RTLD_NOW|RTLD_LOCAL);free(bundle);return library;
#endif
}
static int ui_load(void) {
    if(ui_library)return 1;
    ui_incompatible=0;
    const char *path=getenv("TEYRA_UI_LIBRARY");void *library=NULL;
    if(!path||!*path)library=ui_open_beside_executable();
    else {
#ifdef _WIN32
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,NULL,0);if(n<=0)return 0;
    wchar_t *wide=allocate((size_t)n,sizeof(wchar_t));MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,n);
    library=(void *)LoadLibraryW(wide);free(wide);
#else
    library=dlopen(path,RTLD_NOW|RTLD_LOCAL);
#endif
    }
    if(!library)return 0;
    void *symbols[]={ui_symbol(library,"vr_ui_run"),ui_symbol(library,"vr_ui_clear"),ui_symbol(library,"vr_ui_rect"),ui_symbol(library,"vr_ui_text"),ui_symbol(library,"vr_ui_measure_text"),ui_symbol(library,"vr_ui_semantics_active"),ui_symbol(library,"vr_ui_semantic_text"),ui_symbol(library,"vr_ui_button"),ui_symbol(library,"vr_ui_button_focused"),ui_symbol(library,"vr_ui_abi_version"),ui_symbol(library,"vr_ui_request_redraw"),ui_symbol(library,"vr_ui_input")};
    int invalid=!symbols[0]||!symbols[1]||!symbols[2]||!symbols[3]||!symbols[4]||!symbols[5]||!symbols[6]||!symbols[7]||!symbols[8]||!symbols[9]||!symbols[10]||!symbols[11];
    if(!invalid){VUiAbiVersion version=NULL;_Static_assert(sizeof(version)==sizeof(void *),"native function pointer size differs");memcpy(&version,&symbols[9],sizeof(version));invalid=version()!=5;}
    if(invalid){
        ui_incompatible=1;
#ifdef _WIN32
        FreeLibrary((HMODULE)library);
#else
        dlclose(library);
#endif
        return 0;
    }
    _Static_assert(sizeof(ui_run)==sizeof(void *) && sizeof(ui_clear)==sizeof(void *) && sizeof(ui_rect)==sizeof(void *) && sizeof(ui_text)==sizeof(void *) && sizeof(ui_measure)==sizeof(void *) && sizeof(ui_semantic_active)==sizeof(void *) && sizeof(ui_semantic_text)==sizeof(void *) && sizeof(ui_button)==sizeof(void *) && sizeof(ui_button_focused)==sizeof(void *) && sizeof(ui_request_redraw)==sizeof(void *) && sizeof(ui_input)==sizeof(void *),"native function pointer size differs");
    memcpy(&ui_run,&symbols[0],sizeof(ui_run));memcpy(&ui_clear,&symbols[1],sizeof(ui_clear));memcpy(&ui_rect,&symbols[2],sizeof(ui_rect));memcpy(&ui_text,&symbols[3],sizeof(ui_text));
    memcpy(&ui_measure,&symbols[4],sizeof(ui_measure));
    memcpy(&ui_semantic_active,&symbols[5],sizeof(ui_semantic_active));memcpy(&ui_semantic_text,&symbols[6],sizeof(ui_semantic_text));
    memcpy(&ui_button,&symbols[7],sizeof(ui_button));
    memcpy(&ui_button_focused,&symbols[8],sizeof(ui_button_focused));
    void *api6_version_symbol=ui_symbol(library,"vr_ui_api6_version");void *checkbox_symbol=ui_symbol(library,"vr_ui_checkbox");
    if(api6_version_symbol&&checkbox_symbol){VUiApi6Version api6_version=NULL;_Static_assert(sizeof(api6_version)==sizeof(void *),"native function pointer size differs");memcpy(&api6_version,&api6_version_symbol,sizeof(api6_version));if(api6_version()==6){_Static_assert(sizeof(ui_checkbox)==sizeof(void *),"native function pointer size differs");memcpy(&ui_checkbox,&checkbox_symbol,sizeof(ui_checkbox));}}
    memcpy(&ui_request_redraw,&symbols[10],sizeof(ui_request_redraw));
    memcpy(&ui_input,&symbols[11],sizeof(ui_input));
    void *caret_symbol=ui_symbol(library,"vr_ui_caret");
    _Static_assert(sizeof(ui_caret)==sizeof(void *),"native function pointer size differs");memcpy(&ui_caret,&caret_symbol,sizeof(ui_caret));
    void *selection_symbol=ui_symbol(library,"vr_ui_selection");
    _Static_assert(sizeof(ui_selection)==sizeof(void *),"native function pointer size differs");memcpy(&ui_selection,&selection_symbol,sizeof(ui_selection));
    void *layout_symbol=ui_symbol(library,"vr_ui_input_layout"),*hit_symbol=ui_symbol(library,"vr_ui_input_hit");
    _Static_assert(sizeof(ui_input_layout)==sizeof(void *) && sizeof(ui_input_hit)==sizeof(void *),"native function pointer size differs");
    memcpy(&ui_input_layout,&layout_symbol,sizeof(ui_input_layout));memcpy(&ui_input_hit,&hit_symbol,sizeof(ui_input_hit));
    void *accessible_symbol=ui_symbol(library,"vr_ui_accessible_input");
    _Static_assert(sizeof(ui_accessible_input)==sizeof(void *),"native function pointer size differs");memcpy(&ui_accessible_input,&accessible_symbol,sizeof(ui_accessible_input));
    void *clipboard_read_symbol=ui_symbol(library,"vr_ui_clipboard_read"),*clipboard_write_symbol=ui_symbol(library,"vr_ui_clipboard_write");
    _Static_assert(sizeof(ui_clipboard_read)==sizeof(void *) && sizeof(ui_clipboard_write)==sizeof(void *),"native function pointer size differs");
    memcpy(&ui_clipboard_read,&clipboard_read_symbol,sizeof(ui_clipboard_read));memcpy(&ui_clipboard_write,&clipboard_write_symbol,sizeof(ui_clipboard_write));
    void *drawing[]={ui_symbol(library,"vr_ui_clip_push"),ui_symbol(library,"vr_ui_clip_pop"),ui_symbol(library,"vr_ui_stroke_rect"),ui_symbol(library,"vr_ui_line"),ui_symbol(library,"vr_ui_path"),
        ui_symbol(library,"vr_ui_text_style"),ui_symbol(library,"vr_ui_measure_style"),ui_symbol(library,"vr_ui_text_width"),ui_symbol(library,"vr_ui_text_spans"),ui_symbol(library,"vr_ui_measure_spans")};
    _Static_assert(sizeof(ui_clip_push)==sizeof(void *) && sizeof(ui_text_spans)==sizeof(void *) && sizeof(ui_measure_spans)==sizeof(void *),"native function pointer size differs");
    memcpy(&ui_clip_push,&drawing[0],sizeof(void *));memcpy(&ui_clip_pop,&drawing[1],sizeof(void *));memcpy(&ui_stroke_rect,&drawing[2],sizeof(void *));memcpy(&ui_line,&drawing[3],sizeof(void *));
    memcpy(&ui_path,&drawing[4],sizeof(void *));memcpy(&ui_text_style,&drawing[5],sizeof(void *));memcpy(&ui_measure_style,&drawing[6],sizeof(void *));memcpy(&ui_text_width,&drawing[7],sizeof(void *));
    memcpy(&ui_text_spans,&drawing[8],sizeof(void *));memcpy(&ui_measure_spans,&drawing[9],sizeof(void *));
    void *capture_symbol=ui_symbol(library,"vr_ui_capture_tab");memcpy(&ui_capture_tab,&capture_symbol,sizeof(void *));
    ui_library=library;ui_runtime_cleanup=ui_close;return 1;
}
#ifdef TEYRA_DESKTOP_HMR
static int vr_hot_enabled(void);
static void vr_hot_start(void);
static void vr_hot_poll(void);
#endif
typedef struct {void *body;VUiAdapter adapter;VTask *owner;int invalid_text,scheduler_error;} VUiCall;
static int64_t ui_next_wakeup(void *opaque) {
    VUiCall *call=opaque;
    if(call->owner && call->owner->cancelled)return -2;
    if(task_current!=call->owner)vr_fail(15);
    timer_ready();if(task_head)return 0;
#ifdef TEYRA_DESKTOP_HMR
    const int64_t idle=vr_hot_enabled()?75:-1;
#else
    const int64_t idle=-1;
#endif
    if(!task_timer_len)return idle;
    uint64_t now=vr_time_monotonic(),deadline=task_timers[0]->deadline;
    if(deadline<=now)return 0;
    uint64_t delay=deadline-now;
    if(idle>0 && delay>(uint64_t)idle)return idle;
    return delay>(uint64_t)INT64_MAX?INT64_MAX:(int64_t)delay;
}
static int32_t ui_callback(void *opaque,const VUiEvent *event) {
    VUiCall *call=opaque;if(!event||event->text_len>16u*1024u*1024u||(!event->text&&event->text_len)){call->invalid_text=1;return -1;}
    if(task_current!=call->owner){call->scheduler_error=1;return -1;}
#ifdef TEYRA_DESKTOP_HMR
    if(event->kind==12)vr_hot_poll();
#endif
    if(event->kind==12 && (task_head||task_timer_len) && ui_task_pump(64)<0){call->scheduler_error=1;return -1;}
    if(call->owner && call->owner->cancelled)return 0;
    VStr *text=decode_utf8(event->text,event->text_len);if(!text){call->invalid_text=1;return -1;}
    uint64_t cells[13]={0};
    memcpy(&cells[0],&event->kind,sizeof(event->kind));memcpy(&cells[1],&event->code,sizeof(event->code));
    memcpy(&cells[2],&event->key,sizeof(event->key));memcpy(&cells[3],&event->x,sizeof(double));memcpy(&cells[4],&event->y,sizeof(double));
    memcpy(&cells[5],&event->width,sizeof(double));memcpy(&cells[6],&event->height,sizeof(double));
    memcpy(&cells[7],&event->scale,sizeof(double));memcpy(&cells[8],&event->seconds,sizeof(double));memcpy(&cells[9],&text,sizeof(text));memcpy(&cells[10],&event->flags,sizeof(event->flags));memcpy(&cells[11],&event->selection_anchor,sizeof(event->selection_anchor));memcpy(&cells[12],&event->selection_focus,sizeof(event->selection_focus));
    int32_t result=call->adapter(call->body,cells);vr_str_drop(text);return result;
}
void vr_ui_runtime_run(VResult *out,const VStr *title,int32_t width,int32_t height,void *body,VUiAdapter adapter) {
    if(!ui_load()){result_error(out,ui_incompatible?"native UI service ABI is incompatible with this program":"native UI service is unavailable; place it beside the executable or set TEYRA_UI_LIBRARY");return;}
    size_t length=0;unsigned char *bytes=ui_encode_text(title,&length);if(!bytes){result_error(out,"window title conversion failed");return;}
#ifdef TEYRA_DESKTOP_HMR
    vr_hot_start();
#endif
    VUiCall call={body,adapter,task_current,0,0};int32_t status=ui_run(ui_callback,&call,bytes,length,width,height,ui_next_wakeup);free(bytes);
    if(call.invalid_text){result_error(out,"native UI event contains invalid UTF-8");return;}
    if(call.scheduler_error){result_error(out,"native UI cannot poll tasks in the current synchronous context");return;}
    if(status!=0){result_error(out,"native UI service could not open or run the window");return;}
    memset(out,0,sizeof(*out));out->tag=1;
}
int32_t vr_ui_clear_checked(uint32_t color){return ui_library?ui_clear(color):0;}
int32_t vr_ui_rect_checked(double x,double y,double width,double height,double radius,uint32_t color){return ui_library?ui_rect(x,y,width,height,radius,color):0;}
int32_t vr_ui_text_checked(const VStr *text,double x,double y,double width,double size,uint32_t color){
    if(!ui_library)return 0;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return 0;
    int32_t result=ui_text(bytes,length,x,y,width,size,color);free(bytes);return result;
}
double vr_ui_measure_checked(const VStr *text,double width,double size,uint32_t color){
    if(!ui_library)return -1;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return -1;
    double result=ui_measure(bytes,length,width,size,color);free(bytes);return result;
}
int32_t vr_ui_semantic_text_checked(uint64_t key,const VStr *text,double x,double y,double width,double height){
    if(!ui_library)return 0;int32_t active=ui_semantic_active();if(active<0)return 0;if(!active)return 1;
    size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return 0;
    int32_t result=ui_semantic_text(key,bytes,length,x,y,width,height);free(bytes);return result;
}
int32_t vr_ui_button_checked(uint64_t key,const VStr *text,double x,double y,double width,double height){
    if(!ui_library)return 0;int32_t active=ui_semantic_active();if(active<0)return 0;
    if(!active)return ui_button(key,NULL,0,x,y,width,height);
    size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return 0;
    int32_t result=ui_button(key,bytes,length,x,y,width,height);free(bytes);return result;
}
int32_t vr_ui_checkbox_checked(uint64_t key,const VStr *label,int32_t flags,double x,double y,double width,double height){
    if(!ui_library||!ui_checkbox)return -1;if(flags<0||flags>7)return 0;int32_t active=ui_semantic_active();if(active<0)return 0;
    if(!active)return ui_checkbox(key,NULL,0,flags,x,y,width,height);
    size_t length=0;unsigned char *bytes=ui_encode_text(label,&length);if(!bytes)return 0;
    int32_t result=ui_checkbox(key,bytes,length,flags,x,y,width,height);free(bytes);return result;
}
int32_t vr_ui_input_checked(uint64_t key,const VStr *label,const VStr *value,double x,double y,double width,double height,double caret_x,double caret_y,double caret_height){
    if(!ui_library)return 0;int32_t active=ui_semantic_active();if(active<0)return 0;
    if(!active)return ui_input(key,NULL,0,NULL,0,x,y,width,height,caret_x,caret_y,caret_height);
    size_t label_len=0,value_len=0;unsigned char *label_bytes=ui_encode_text(label,&label_len);unsigned char *value_bytes=ui_encode_text(value,&value_len);
    if(!label_bytes||!value_bytes){free(label_bytes);free(value_bytes);return 0;}
    int32_t result=ui_input(key,label_bytes,label_len,value_bytes,value_len,x,y,width,height,caret_x,caret_y,caret_height);
    free(label_bytes);free(value_bytes);return result;
}
/* Caret is an optional backwards-compatible ABI capability. */
void vr_ui_caret_checked(double *out,const VStr *text,double width,double size,uint32_t color,int32_t start,int32_t end,int32_t trailing){
    out[0]=0.0;out[1]=0.0;out[2]=-1.0;if(!ui_library||!ui_caret)return;
    size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return;
    if(!ui_caret(bytes,length,width,size,color,start,end,trailing,out))out[2]=-1.0;free(bytes);
}
int32_t vr_ui_selection_checked(const VStr *text,double x,double y,double width,double size,uint32_t text_color,uint32_t selection_color,int32_t start,int32_t end){
    if(!ui_library||!ui_selection)return 0;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return 0;
    int32_t result=ui_selection(bytes,length,x,y,width,size,text_color,selection_color,start,end);free(bytes);return result;
}
int32_t vr_ui_input_layout_checked(uint64_t key,double x,double y,double width,double size,uint32_t color){
    return ui_library&&ui_input_layout?ui_input_layout(key,x,y,width,size,color):0;
}
int32_t vr_ui_input_hit_checked(uint64_t key,const VStr *text,double x,double y){
    if(!ui_library||!ui_input_hit)return -1;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return -1;
    int32_t result=ui_input_hit(key,bytes,length,x,y);free(bytes);return result;
}
int32_t vr_ui_semantics_active_checked(void){return ui_library?ui_semantic_active():-1;}
int32_t vr_ui_accessible_input_checked(uint64_t key,const VStr *text,const VArr *bounds,int32_t anchor,int32_t focus){
    if(!ui_library||!ui_accessible_input||!bounds||bounds->width!=8)return 0;
    if(bounds->len>65536||!ui_text_is_lossless(text))return 1;
    size_t n=0;unsigned char *bytes=ui_encode_text(text,&n);if(!bytes)return 0;
    int32_t *indices=allocate(bounds->len,sizeof(int32_t));
    for(size_t i=0;i<bounds->len;i++)memcpy(&indices[i],bounds->data+i*8,sizeof(int32_t));
    int32_t result=ui_accessible_input(key,bytes,n,indices,bounds->len,anchor,focus);free(indices);free(bytes);return result;
}
int32_t vr_ui_button_focused_checked(uint64_t key){return ui_library?ui_button_focused(key):0;}
int32_t vr_ui_request_redraw_checked(void){return ui_library?ui_request_redraw():0;}
typedef struct {VStr *text;int calls,valid;} VUiClipboardCapture;
static int32_t ui_receive_clipboard(void *context,const uint16_t *units,size_t len){
    VUiClipboardCapture *capture=context;
    if(!capture)return 0;
    if(capture->calls){capture->valid=0;return 0;}
    capture->calls=1;
    if(len>8u*1024u*1024u||(len&&(!units||(uintptr_t)units%_Alignof(uint16_t)!=0))){capture->valid=0;return 0;}
    capture->text=vr_str_new(units,len);return 1;
}
void vr_ui_clipboard_read_checked(VResult *out){
    if(!ui_library||!ui_clipboard_read){result_error(out,"clipboard service is unavailable");return;}
    VUiClipboardCapture capture={NULL,0,1};
    int32_t status=ui_clipboard_read(&capture,ui_receive_clipboard);
    if(status!=1||capture.calls!=1||!capture.valid||!capture.text){vr_str_drop(capture.text);result_error(out,"clipboard text is unavailable");return;}
    memset(out,0,sizeof(*out));out->tag=1;out->payload.text=capture.text;
}
int32_t vr_ui_clipboard_write_checked(const VStr *value){
    if(!ui_library||!ui_clipboard_write||!value||value->len>8u*1024u*1024u||!ui_text_is_lossless(value))return 0;
    return ui_clipboard_write(value->data,value->len)==1;
}
int32_t vr_ui_clip_push_checked(double x,double y,double width,double height){return ui_library&&ui_clip_push?ui_clip_push(x,y,width,height):0;}
int32_t vr_ui_clip_pop_checked(void){return ui_library&&ui_clip_pop?ui_clip_pop():0;}
int32_t vr_ui_capture_tab_checked(uint64_t key){return ui_library&&ui_capture_tab?ui_capture_tab(key):0;}
int32_t vr_ui_stroke_rect_checked(double x,double y,double width,double height,double radius,double stroke,uint32_t color){
    return ui_library&&ui_stroke_rect?ui_stroke_rect(x,y,width,height,radius,stroke,color):0;
}
int32_t vr_ui_line_checked(double x1,double y1,double x2,double y2,double stroke,uint32_t color){return ui_library&&ui_line?ui_line(x1,y1,x2,y2,stroke,color):0;}
int32_t vr_ui_path_checked(const VStr *path,double x,double y,double scale,uint32_t fill,uint32_t stroke,double width){
    if(!ui_library||!ui_path)return 0;size_t length=0;unsigned char *bytes=ui_encode_text(path,&length);if(!bytes)return 0;
    int32_t result=ui_path(bytes,length,x,y,scale,fill,stroke,width);free(bytes);return result;
}
int32_t vr_ui_text_style_checked(const VStr *text,double x,double y,double width,double size,uint32_t color,int32_t flags,int32_t max_lines){
    if(!ui_library||!ui_text_style)return 0;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return 0;
    int32_t result=ui_text_style(bytes,length,x,y,width,size,color,flags,max_lines);free(bytes);return result;
}
double vr_ui_measure_style_checked(const VStr *text,double width,double size,int32_t flags,int32_t max_lines){
    if(!ui_library||!ui_measure_style)return -1;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return -1;
    double result=ui_measure_style(bytes,length,width,size,flags,max_lines);free(bytes);return result;
}
double vr_ui_text_width_checked(const VStr *text,double size,int32_t flags){
    if(!ui_library||!ui_text_width)return -1;size_t length=0;unsigned char *bytes=ui_encode_text(text,&length);if(!bytes)return -1;
    double result=ui_text_width(bytes,length,size,flags);free(bytes);return result;
}
/* Spans arrive as parallel Teyra arrays; every text is encoded for display and
   released before return, whether or not the native call succeeds. */
typedef struct {size_t count;unsigned char **texts;size_t *lens;uint32_t *colors;int32_t *flags;} VUiSpans;
static void ui_spans_free(VUiSpans *spans){
    if(spans->texts)for(size_t i=0;i<spans->count;i++)free(spans->texts[i]);
    free(spans->texts);free(spans->lens);free(spans->colors);free(spans->flags);
}
static int ui_spans_encode(VUiSpans *spans,const VArr *texts,const VArr *colors,const VArr *flags){
    memset(spans,0,sizeof(*spans));
    if(!texts||!flags||texts->len!=flags->len||texts->len>4096||flags->width!=8||(colors&&(colors->len!=texts->len||colors->width!=8)))return 0;
    size_t n=texts->len;spans->count=n;if(!n)return 1;
    spans->texts=allocate(n,sizeof(unsigned char *));memset(spans->texts,0,n*sizeof(unsigned char *));
    spans->lens=allocate(n,sizeof(size_t));spans->flags=allocate(n,sizeof(int32_t));
    if(colors)spans->colors=allocate(n,sizeof(uint32_t));
    for(size_t i=0;i<n;i++){
        spans->texts[i]=ui_encode_text(((VStr **)texts->data)[i],&spans->lens[i]);if(!spans->texts[i])return 0;
        memcpy(&spans->flags[i],flags->data+i*8,sizeof(int32_t));
        if(colors)memcpy(&spans->colors[i],colors->data+i*8,sizeof(uint32_t));
    }
    return 1;
}
int32_t vr_ui_text_spans_checked(const VArr *texts,const VArr *colors,const VArr *flags,double x,double y,double width,double size,int32_t max_lines){
    if(!ui_library||!ui_text_spans||!colors)return 0;VUiSpans spans;
    if(!ui_spans_encode(&spans,texts,colors,flags)){ui_spans_free(&spans);return 0;}
    int32_t result=ui_text_spans((const unsigned char *const *)spans.texts,spans.lens,spans.colors,spans.flags,spans.count,x,y,width,size,max_lines);
    ui_spans_free(&spans);return result;
}
double vr_ui_measure_spans_checked(const VArr *texts,const VArr *flags,double width,double size,int32_t max_lines){
    if(!ui_library||!ui_measure_spans)return -1;VUiSpans spans;
    if(!ui_spans_encode(&spans,texts,NULL,flags)){ui_spans_free(&spans);return -1;}
    double result=ui_measure_spans((const unsigned char *const *)spans.texts,spans.lens,spans.flags,spans.count,width,size,max_lines);
    ui_spans_free(&spans);return result;
}
/* Optional RadioGroup API 7. Its symbols are resolved only after ABI 5 has loaded. */
typedef uint32_t (*VUiApi7Version)(void);
typedef int32_t (*VUiRadioGroup)(uint64_t,const unsigned char *,size_t,const unsigned char *,size_t,int32_t,int32_t,int32_t,int32_t,double,double,double,double);
typedef int32_t (*VUiRadioOption)(uint64_t,uint64_t,int32_t,const unsigned char *,size_t,const unsigned char *,size_t,int32_t,double,double,double,double);
static VUiRadioGroup ui_radio_group=NULL;static VUiRadioOption ui_radio_option=NULL;static int ui_radio_checked=0;
static void ui_radio_load(void){if(ui_radio_checked||!ui_library)return;ui_radio_checked=1;void *version_symbol=ui_symbol(ui_library,"vr_ui_api7_version");void *group_symbol=ui_symbol(ui_library,"vr_ui_radio_group");void *option_symbol=ui_symbol(ui_library,"vr_ui_radio_option");if(!version_symbol||!group_symbol||!option_symbol)return;VUiApi7Version version=NULL;_Static_assert(sizeof(version)==sizeof(void *),"native function pointer size differs");memcpy(&version,&version_symbol,sizeof(version));if(version()!=7)return;memcpy(&ui_radio_group,&group_symbol,sizeof(ui_radio_group));memcpy(&ui_radio_option,&option_symbol,sizeof(ui_radio_option));}
int32_t vr_ui_radio_group_checked(uint64_t key,const VStr *label,const VStr *value,int32_t flags,int32_t orientation,int32_t active_index,int32_t option_count,double x,double y,double width,double height){if(!ui_library&&!ui_load())return -1;int32_t active=ui_semantic_active();if(active==0)return 1;if(active<0)return -1;ui_radio_load();if(!ui_radio_group||!ui_radio_option)return -1;if(option_count<0||option_count>65536||flags<0||flags>7)return 0;size_t label_len=0,value_len=0;unsigned char *label_bytes=ui_encode_text(label,&label_len);unsigned char *value_bytes=ui_encode_text(value,&value_len);if(!label_bytes||!value_bytes){free(label_bytes);free(value_bytes);return 0;}int32_t result=ui_radio_group(key,label_bytes,label_len,value_bytes,value_len,flags,orientation,active_index,option_count,x,y,width,height);free(label_bytes);free(value_bytes);return result;}
int32_t vr_ui_radio_option_checked(uint64_t group_key,uint64_t option_key,int32_t index,const VStr *label,const VStr *value,int32_t flags,double x,double y,double width,double height){if(!ui_library&&!ui_load())return -1;int32_t active=ui_semantic_active();if(active==0)return 1;if(active<0)return -1;ui_radio_load();if(!ui_radio_group||!ui_radio_option)return -1;if(index<0||index>=65536||flags<0||flags>7)return 0;size_t label_len=0,value_len=0;unsigned char *label_bytes=ui_encode_text(label,&label_len);unsigned char *value_bytes=ui_encode_text(value,&value_len);if(!label_bytes||!value_bytes){free(label_bytes);free(value_bytes);return 0;}int32_t result=ui_radio_option(group_key,option_key,index,label_bytes,label_len,value_bytes,value_len,flags,x,y,width,height);free(label_bytes);free(value_bytes);return result;}
