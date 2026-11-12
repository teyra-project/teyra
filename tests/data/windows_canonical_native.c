#include <stdint.h>
#include <stddef.h>
#include <wchar.h>
typedef struct { size_t len; uint16_t *data; } VStr;
typedef struct { uint64_t tag; union { VStr *text; void *pointer; } payload; } VResult;
extern void vr_file_canonicalize(VResult *, const VStr *);
extern void vr_print_string(const VStr *);
extern void vr_str_drop(VStr *);
int wmain(int argc, wchar_t **argv) {
    if (argc != 2 || sizeof(wchar_t) != sizeof(uint16_t)) return 2;
    VStr input = { wcslen(argv[1]), (uint16_t *)argv[1] };
    VResult result;
    vr_file_canonicalize(&result, &input);
    vr_print_string(result.payload.text);
    vr_str_drop(result.payload.text);
    return result.tag ? 0 : 1;
}
