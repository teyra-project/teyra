#include <stdint.h>

// Small record passed and returned by value. Two eight-byte cells on the
// checked macOS arm64 ABI; the compiler test keeps the layout explicit.
typedef struct TeyraPairValue {
    int64_t left;
    double score;
} TeyraPairValue;

typedef struct TeyraPairResult {
    int64_t left;
    double score;
} TeyraPairResult;

typedef int64_t (*TeyraPairCallback)(TeyraPairValue value);
typedef TeyraPairResult (*TeyraPairResultCallback)(TeyraPairValue value);

static inline int64_t teyra_call_pair(TeyraPairCallback callback) {
    TeyraPairValue value;
    value.left = 20;
    value.score = 2.5;
    return callback(value);
}

static inline TeyraPairResult teyra_call_pair_result(TeyraPairResultCallback callback) {
    TeyraPairValue value;
    value.left = 41;
    value.score = 1.25;
    return callback(value);
}
