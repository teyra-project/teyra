/* Included in the Wine cross-platform suite with the actual native runtime. */
#include "runtime.c"

static int expect_path(const wchar_t *input,const wchar_t *expected) {
    const char *error=NULL;
    VStr *value=file_windows_canonical(input,wcslen(input),&error);
    if(!value || error || value->len!=wcslen(expected) || memcmp(value->data,expected,value->len*sizeof(uint16_t))!=0) {
        if(value)vr_str_drop(value);
        return 0;
    }
    vr_str_drop(value);return 1;
}
static int expect_error(const wchar_t *input,const char *expected) {
    const char *error=NULL;
    VStr *value=file_windows_canonical(input,wcslen(input),&error);
    if(value){vr_str_drop(value);return 0;}
    return error && strcmp(error,expected)==0;
}
int main(void) {
    if(!expect_path(L"\\\\?\\C:\\one\\two",L"C:\\one\\two"))return 1;
    if(!expect_path(L"\\\\?\\UNC\\server\\share\\name",L"\\\\server\\share\\name"))return 2;
    if(!expect_path(L"C:\\ordinary",L"C:\\ordinary"))return 3;
    if(!expect_error(L"\\\\?\\UNC\\server", "unsupported canonical Windows path"))return 4;
    if(!expect_error(L"\\\\?\\Volume{123}\\file", "unsupported canonical Windows path"))return 5;
    if(!expect_error(L"relative\\file", "unsupported canonical Windows path"))return 6;
    if(!expect_error(L"\\\\?\\C:\\dir\\NUL.txt", "canonical Windows path requires an extended prefix"))return 9;
    if(!expect_error(L"\\\\?\\C:\\dir\\file.", "canonical Windows path requires an extended prefix"))return 10;
    if(!expect_error(L"\\\\?\\C:\\dir\\com\u00b9.log", "canonical Windows path requires an extended prefix"))return 11;
    if(!expect_error(L"\\\\?\\C:\\dir\\nul .txt", "canonical Windows path requires an extended prefix"))return 12;
    wchar_t longpath[270];longpath[0]=L'C';longpath[1]=L':';longpath[2]=L'\\';
    for(size_t i=3;i<269;i++)longpath[i]=L'a';longpath[269]=0;
    if(!expect_error(longpath, "canonical Windows path exceeds current path limit"))return 7;
    wchar_t surrogate[]={L'\\',L'\\',L'?',L'\\',L'C',L':',L'\\',0xD800,0};
    const char *error=NULL;VStr *value=file_windows_canonical(surrogate,8,&error);
    if(!value||error||value->len!=4||value->data[3]!=0xD800){if(value)vr_str_drop(value);return 8;}
    vr_str_drop(value);
    puts("windows canonical path forms ok");return 0;
}
