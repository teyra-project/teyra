#include <stdint.h>

// Small record passed and returned by value. Two eight-byte cells on the
// checked macOS arm64 ABI; the compiler test keeps the layout explicit.
typedef struct VeyraPairValue {
    int64_t left;
    double score;
} VeyraPairValue;

typedef struct VeyraPairResult {
    int64_t left;
    double score;
} VeyraPairResult;

typedef int64_t (*VeyraPairCallback)(VeyraPairValue value);
typedef VeyraPairResult (*VeyraPairResultCallback)(VeyraPairValue value);

static inline int64_t veyra_call_pair(VeyraPairCallback callback) {
    VeyraPairValue value;
    value.left = 20;
    value.score = 2.5;
    return callback(value);
}

static inline VeyraPairResult veyra_call_pair_result(VeyraPairResultCallback callback) {
    VeyraPairValue value;
    value.left = 41;
    value.score = 1.25;
    return callback(value);
}
