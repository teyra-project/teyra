/* Minimal runtime for compiler/int/emit.te's experimental integer subset. */
#include <stdio.h>
#include <stdlib.h>

_Noreturn void teyra_subset_fail(int code) {
    const char *message = "panic";
    if (code == 1) message = "integer overflow";
    else if (code == 2) message = "division by zero";
    else if (code == 3) message = "index out of bounds";
    else if (code == 4) message = "allocation failed or size overflow";
    else if (code == 10) message = "shift count out of range";
    fprintf(stderr, "Teyra runtime error: %s\n", message);
    fflush(NULL);
    exit(70);
}
