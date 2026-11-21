/* Freestanding probe for the checked native layout contract. It needs no
   libc and compiles for 32-bit and 64-bit freestanding targets. */
#include "runtime_layout_abi.h"

#if __SIZEOF_POINTER__ == 4
#define VEYRA_RESULT_TYPE VResult32
#else
#define VEYRA_RESULT_TYPE VResult64
#endif

int veyra_runtime_layout_probe(void) {
    return (int)(sizeof(VEYRA_RESULT_TYPE) + _Alignof(VEYRA_RESULT_TYPE) + sizeof(void *));
}
