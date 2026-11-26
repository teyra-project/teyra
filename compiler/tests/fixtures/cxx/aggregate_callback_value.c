#include "aggregate_callback_value.h"

int64_t teyra_pair_entry(TeyraPairCallback callback) {
    return teyra_call_pair(callback);
}

TeyraPairResult teyra_pair_result_entry(TeyraPairResultCallback callback) {
    return teyra_call_pair_result(callback);
}
