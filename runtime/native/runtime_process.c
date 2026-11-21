/* Appended only when std/process.run is reachable in the checked program. */
static int process_has_nul(const VStr *value) {
    for(size_t i=0;i<value->len;i++) if(value->data[i]==0) return 1;
    return 0;
}
#if defined(__ANDROID__) && __ANDROID_API__ < 28
#include <paths.h>
/* Allocate one bounded PATH scratch buffer before fork. The child uses only
   async-signal-safe calls and reports exec failure through a CLOEXEC pipe. */
static int process_android_spawnp(pid_t *child_out,char *const argv[],char *const environment[]) {
    const char *path=NULL;char *storage=NULL;size_t command_len=0;
    if(!strchr(argv[0],'/')) {
        path=getenv("PATH");if(!path) path=_PATH_DEFPATH;
        size_t path_len=strlen(path);command_len=strlen(argv[0]);
        if(command_len>SIZE_MAX-2 || path_len>SIZE_MAX-command_len-2) return E2BIG;
        storage=allocate(path_len+command_len+2,1);
    }
    int channel[2];
    if(pipe2(channel,O_CLOEXEC)) {
        int error=errno;free(storage);return error;
    }
    /* Snapshot the descriptor bound before fork. The child may only call
       async-signal-safe functions, so it closes unrelated descriptors with a
       bounded loop instead of walking /proc or resolving libc state. */
    long max_descriptor=sysconf(_SC_OPEN_MAX);
    if(max_descriptor<0 || max_descriptor>65536) max_descriptor=65536;
    pid_t child=fork();
    if(child==0) {
        close(channel[0]);
        for(int descriptor=3;descriptor<max_descriptor;descriptor++) {
            if(descriptor!=channel[1]) close(descriptor);
        }
        int error=ENOENT,denied=0;const char *cursor=path;
        for(;;) {
            const char *file=argv[0];
            if(path) {
                char *next=storage;
                while(*cursor && *cursor!=':') *next++=*cursor++;
                if(next!=storage) *next++='/';
                for(size_t i=0;i<command_len;i++) *next++=argv[0][i];
                *next=0;file=storage;
            }
            execve(file,argv,environment);
            error=errno;
            if(!path) break;
            if(error==EACCES) denied=1;
            else if(error!=ENOENT && error!=ENOTDIR) break;
            if(!*cursor){error=denied?EACCES:ENOENT;break;}
            cursor++;
        }
        const unsigned char *bytes=(const unsigned char *)&error;size_t remaining=sizeof(error);
        while(remaining) {
            ssize_t written=write(channel[1],bytes,remaining);
            if(written>0){bytes+=(size_t)written;remaining-=(size_t)written;}
            else if(written<0 && errno==EINTR) continue;
            else break;
        }
        _exit(127);
    }
    int error=child<0?errno:0;close(channel[1]);
    if(child>0) {
        size_t received=0;unsigned char *bytes=(unsigned char *)&error;
        while(received<sizeof(error)) {
            ssize_t n=read(channel[0],bytes+received,sizeof(error)-received);
            if(n>0) received+=(size_t)n;
            else if(n==0) break;
            else if(errno!=EINTR){error=errno;received=sizeof(error);break;}
        }
        if(received && received!=sizeof(error)) error=EIO;
        if(error) {
            int status;while(waitpid(child,&status,0)<0 && errno==EINTR){}
        } else *child_out=child;
    }
    close(channel[0]);free(storage);return error;
}
#endif
#ifdef _WIN32
/* Quote each word using the Microsoft C argv rules, including empty strings,
   quotes, runs of backslashes before a quote, and trailing backslashes. */
static int command_unit(wchar_t *line,size_t *len,wchar_t unit) {
    if(*len>=32766) return 0;
    line[(*len)++]=unit;return 1;
}
static int command_word(wchar_t *line,size_t *len,const VStr *word) {
    if(word->len>=32767) return 0;
    int quoted=!word->len;
    for(size_t i=0;i<word->len;i++) {
        if(word->data[i]==' ' || word->data[i]=='\t' || word->data[i]=='"'){quoted=1;break;}
    }
    if(!quoted) {
        for(size_t i=0;i<word->len;i++) if(!command_unit(line,len,word->data[i])) return 0;
        return 1;
    }
    if(!command_unit(line,len,L'"')) return 0;
    size_t i=0;
    while(i<word->len) {
        size_t slashes=0;
        while(i<word->len && word->data[i]=='\\'){slashes++;i++;}
        if(i==word->len || word->data[i]=='"') slashes*=2;
        while(slashes--) if(!command_unit(line,len,L'\\')) return 0;
        if(i==word->len) break;
        if(word->data[i]=='"' && !command_unit(line,len,L'\\')) return 0;
        if(!command_unit(line,len,word->data[i++])) return 0;
    }
    return command_unit(line,len,L'"');
}
static void process_windows_error(VResult *out,const char *operation,DWORD code) {
    char message[128];snprintf(message,sizeof(message),"%s (Windows error %lu)",operation,(unsigned long)code);result_error(out,message);
}
#endif
void vr_process_run(VResult *out,const VStr *program,const VArr *arguments) {
    if(!program->len){result_error(out,"process executable must not be empty");return;}
    if(arguments->len>INT32_MAX){result_error(out,"too many process arguments");return;}
    if(process_has_nul(program)){result_error(out,"process executable contains NUL");return;}
    for(size_t i=0;i<arguments->len;i++) {
        if(process_has_nul(((VStr **)arguments->data)[i])){result_error(out,"process argument contains NUL");return;}
    }
#ifdef _WIN32
    for(size_t i=0;i<program->len;i++) if(program->data[i]=='"') {result_error(out,"process executable contains a quote");return;}
    wchar_t *line=allocate(32767,sizeof(wchar_t));size_t len=0;
    int valid=command_word(line,&len,program);
    for(size_t i=0;i<arguments->len && valid;i++) {
        valid=command_unit(line,&len,L' ') && command_word(line,&len,((VStr **)arguments->data)[i]);
    }
    if(!valid){free(line);result_error(out,"Windows process command line exceeds 32767 UTF-16 units");return;}
    line[len]=0;
    STARTUPINFOW startup={0};startup.cb=sizeof(startup);
    PROCESS_INFORMATION child={0};
    BOOL launched=CreateProcessW(NULL,line,NULL,NULL,TRUE,0,NULL,NULL,&startup,&child);
    DWORD error=GetLastError();free(line);
    if(!launched){process_windows_error(out,"cannot start process",error);return;}
    CloseHandle(child.hThread);
    DWORD waited=WaitForSingleObject(child.hProcess,INFINITE),code=0;
    if(waited!=WAIT_OBJECT_0 || !GetExitCodeProcess(child.hProcess,&code)) {
        error=GetLastError();CloseHandle(child.hProcess);process_windows_error(out,"cannot wait for process",error);return;
    }
    CloseHandle(child.hProcess);
    if(code>INT32_MAX){result_error(out,"process exit status is outside int range");return;}
#else
    size_t count=arguments->len+1;
    char **argv=allocate(count+1,sizeof(char *));size_t converted=0;
    for(size_t i=0;i<count;i++) {
        const VStr *value=i?((VStr **)arguments->data)[i-1]:program;
        size_t size;argv[i]=(char *)encode_utf8(value,&size);
        if(!argv[i]) break;
        converted++;
    }
    if(converted!=count) {
        for(size_t i=0;i<converted;i++) free(argv[i]);free(argv);
        result_error(out,"process arguments contain an unpaired UTF-16 surrogate");return;
    }
    argv[count]=NULL;
#ifdef __APPLE__
    char **environment=*_NSGetEnviron();
#else
    char **environment=environ;
#endif
    pid_t child;
#if defined(__ANDROID__) && __ANDROID_API__ >= 28 && defined(POSIX_SPAWN_CLOEXEC_DEFAULT)
    /* The legacy path below API 33 still must not leak unrelated parent
       descriptors into the child. Bionic's CLOEXEC_DEFAULT keeps only 0-2. */
    posix_spawnattr_t attributes;
    int configured=posix_spawnattr_init(&attributes);
    int launched;
    if(configured) launched=configured;
    else {
        configured=posix_spawnattr_setflags(&attributes,POSIX_SPAWN_CLOEXEC_DEFAULT);
        if(configured) launched=configured;
        else launched=posix_spawnp(&child,argv[0],NULL,&attributes,argv,environment);
        posix_spawnattr_destroy(&attributes);
    }
#elif defined(__ANDROID__) && __ANDROID_API__ < 28
    int launched=process_android_spawnp(&child,argv,environment);
#else
    int launched=posix_spawnp(&child,argv[0],NULL,NULL,argv,environment);
#endif
    for(size_t i=0;i<count;i++) free(argv[i]);free(argv);
    if(launched){result_error(out,strerror(launched));return;}
    int status;pid_t waited;
    do {waited=waitpid(child,&status,0);} while(waited<0 && errno==EINTR);
    if(waited<0){result_error(out,strerror(errno));return;}
    if(!WIFEXITED(status)) {
        char message[96];snprintf(message,sizeof(message),"process terminated by signal %d",WIFSIGNALED(status)?WTERMSIG(status):0);result_error(out,message);return;
    }
    int code=WEXITSTATUS(status);
#endif
    memset(out,0,sizeof(*out));out->tag=1;out->payload.integer=(int32_t)code;
}
