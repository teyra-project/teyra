/* Freestanding probe for the checked native layout contract. It needs no
   libc and compiles for 32-bit and 64-bit freestanding targets. */
#include "runtime_layout_abi.h"

#if __SIZEOF_POINTER__ == 4
#define TEYRA_RESULT_TYPE VResult32
#else
#define TEYRA_RESULT_TYPE VResult64
#endif

int teyra_runtime_layout_probe(void) {
    return (int)(sizeof(TEYRA_RESULT_TYPE) + _Alignof(TEYRA_RESULT_TYPE) + sizeof(void *));
}
