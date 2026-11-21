#include <stdint.h>

typedef struct CallbackValue {
    void* payload;
} CallbackValue;

typedef struct CallbackResult {
    void* payload;
} CallbackResult;

static inline CallbackResult install_callback(int (*callback)(CallbackValue*, CallbackValue)) {
    CallbackValue input;
    input.payload = (void*)(uintptr_t)7;
    CallbackValue output;
    output.payload = 0;
    CallbackResult result;
    result.payload = 0;
    if (callback(&output, input) == 0) {
        result.payload = output.payload;
    }
    return result;
}
