#pragma once

#include "dag/scheduler.hpp"
#include <stdexcept>

namespace dag {

struct TensorPolicyStall : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct TensorInput {
    std::size_t producer;
    Tick bytes;
};

struct TensorTask {
    Tick duration, workspace, release;
    std::size_t device;
    std::vector<TensorInput> inputs;
};

struct Transfer {
    std::size_t producer, consumer, source, destination;
    Tick start, end;
};

struct TensorSchedule {
    std::vector<Placement> tasks;
    std::vector<Transfer> transfers;
    Tick makespan = 0;
};

// Fixed placement, non-preemptive computation, one serial channel per
// directed device pair. Bandwidth is bytes/tick. Each edge owns its tensor;
// fan-out is not reference-counted sharing. Copy and computation may overlap.
// Compute workspace and all output buffers are reserved at kernel start.
// A local input is retained until its consumer ends; for a remote input, the
// source is retained until copy end and destination from copy start to kernel
// end. Zero-byte edges impose a dependency but have no transfer.
// Invalid inputs throw invalid_argument. A greedy stall throws TensorPolicyStall
// and is not proof that another launch order is infeasible. If actual event
// time is unrepresentable, throws overflow_error.
TensorSchedule schedule_tensors(const std::vector<TensorTask>& tasks,
                                const std::vector<Device>& devices,
                                Tick bandwidth);

} // namespace dag
