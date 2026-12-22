#pragma once

#include "dag/tensor.hpp"

namespace dag {

// Preserve a successful greedy schedule. On a greedy policy stall, search
// bounded serialized task orders. Exhausted search is not a proof of
// infeasibility under the more general concurrent model. A zero state
// budget disables recovery.
TensorSchedule schedule_tensors_resilient(
    const std::vector<TensorTask>& tasks,
    const std::vector<Device>& devices,
    Tick bandwidth,
    std::size_t state_budget = 10000);

} // namespace dag
