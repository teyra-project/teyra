#include "aggregate_callback_value.h"

int64_t veyra_pair_entry(VeyraPairCallback callback) {
    return veyra_call_pair(callback);
}

VeyraPairResult veyra_pair_result_entry(VeyraPairResultCallback callback) {
    return veyra_call_pair_result(callback);
}
