/* Test-only Wine 8 compatibility: newer Windows exports ProcessPrng here.
   This delegates to Wine's own BCrypt RNG; it does not intercept clipboard APIs. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <stdint.h>
__declspec(dllexport) BOOLEAN WINAPI ProcessPrng(PBYTE output, SIZE_T size) {
    while (size) {
        ULONG count = size > UINT32_MAX ? UINT32_MAX : (ULONG)size;
        if (BCryptGenRandom(NULL, output, count, BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) return FALSE;
        output += count;
        size -= count;
    }
    return TRUE;
}
