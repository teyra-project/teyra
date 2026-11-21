#include <stdint.h>

typedef union NamedValue {
    int32_t as_int;
    float as_f32;
    uint64_t as_bits;
} NamedValue;

static inline int32_t take_named(int32_t tag, NamedValue value, int32_t rank) {
    return tag + value.as_int + rank;
}

static inline NamedValue make_named(int32_t value) {
    NamedValue result;
    result.as_bits = 0;
    result.as_int = value;
    return result;
}
