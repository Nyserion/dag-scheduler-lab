#include "dag/tensor_resilient.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <numeric>
#include <set>
#include <stdexcept>
#include <unordered_map>

namespace dag {
namespace {

using Id = std::size_t;
constexpr Tick max_tick = std::numeric_limits<Tick>::max();

struct Node {
    std::vector<Id> children;
    Id pending = 0;
    Tick outputs = 0;
    Tick reclaim = 0;
    Tick extra = 0;
    Tick copy_ticks = 0;
    bool possible = true;
};

Tick copy_duration(Tick bytes, Tick bandwidth) {
    return bytes / bandwidth + (bytes % bandwidth != 0);
}

TensorSchedule materialize(const std::vector<TensorTask>& tasks, Tick bandwidth,
                           const std::vector<Id>& order) {
    TensorSchedule result{std::vector<Placement>(tasks.size()), {}, 0};
    Tick now = 0;
    for (Id id : order) {
        const auto& task = tasks[id];
        for (const auto& edge : task.inputs) {
            const Id src = tasks[edge.producer].device;
            if (!edge.bytes || src == task.device) continue;
            const Tick end = now + copy_duration(edge.bytes, bandwidth);
            result.transfers.push_back({edge.producer, id, src, task.device, now, end});
            now = end;
        }
        const Tick start = std::max(now, task.release);
        now = start + task.duration;
        result.tasks[id] = {task.device, start, now};
    }
    result.makespan = now;
    return result;
}

TensorSchedule serial_recovery(const std::vector<TensorTask>& tasks,
                               const std::vector<Device>& devices,
                               Tick bandwidth, Id budget) {
    const Id n = tasks.size();
    std::vector<Node> nodes(n);
    for (Id id = 0; id < n; ++id) {
        nodes[id].pending = tasks[id].inputs.size();
        for (const auto& edge : tasks[id].inputs) {
            auto& parent = nodes[edge.producer];
            parent.children.push_back(id);
            parent.outputs += edge.bytes; // validated by the greedy pass
        }
    }
    for (Id id = 0; id < n; ++id) {
        const auto& task = tasks[id];
        auto& node = nodes[id];
        node.extra = task.workspace + node.outputs;
        const Tick cap = devices[task.device].memory;
        Tick incoming = 0;
        for (const auto& edge : task.inputs) {
            incoming += std::min(edge.bytes, max_tick - incoming);
            if (tasks[edge.producer].device == task.device) continue;
            const Tick duration = copy_duration(edge.bytes, bandwidth);
            if (edge.bytes > cap - node.extra || duration > max_tick - node.copy_ticks) {
                node.possible = false;
            } else {
                node.extra += edge.bytes;
                node.copy_ticks += duration;
            }
        }
        node.reclaim = incoming - node.outputs;
    }

    // Rank is static, so a stack frame only needs an index, not a ready-set copy.
    std::vector<Id> by_rank(n), rank(n);
    std::iota(by_rank.begin(), by_rank.end(), Id{0});
    std::sort(by_rank.begin(), by_rank.end(), [&](Id a, Id b) {
        if (nodes[a].reclaim != nodes[b].reclaim) return nodes[a].reclaim > nodes[b].reclaim;
        if (tasks[a].release != tasks[b].release) return tasks[a].release < tasks[b].release;
        return a < b;
    });
    std::set<Id> ready;
    for (Id r = 0; r < n; ++r) {
        rank[by_rank[r]] = r;
        if (!nodes[by_rank[r]].pending) ready.insert(r);
    }
    std::vector<Tick> free;
    for (const auto& device : devices) free.push_back(device.memory);

    struct Frame { Id next_rank; Tick now; };
    std::vector<Frame> stack{{0, 0}};
    std::vector<Id> order;
    // Between kernels, each unconsumed edge lives only at its producer. The
    // completed set fixes all live bytes; an earlier finish dominates a later one.
    const bool use_mask = n <= 64;
    std::uint64_t mask = 0;
    std::unordered_map<std::uint64_t, Tick> earliest;
    while (!stack.empty()) {
        if (order.size() == n) return materialize(tasks, bandwidth, order);
        auto& frame = stack.back();
        const auto it = ready.lower_bound(frame.next_rank);
        if (it == ready.end()) {
            stack.pop_back();
            if (order.empty()) break;
            const Id id = order.back();
            order.pop_back();
            const auto& task = tasks[id];
            auto& node = nodes[id];
            free[task.device] += node.outputs;
            for (const auto& edge : task.inputs) free[tasks[edge.producer].device] -= edge.bytes;
            for (Id child : node.children)
                if (nodes[child].pending++ == 0) ready.erase(rank[child]);
            ready.insert(rank[id]);
            if (use_mask) mask ^= std::uint64_t{1} << id;
            continue;
        }
        if (budget == 0)
            throw TensorPolicyStall("tensor recovery search budget exhausted; feasibility unknown");
        --budget;
        frame.next_rank = *it + 1;
        const Id id = by_rank[*it];
        const auto& task = tasks[id];
        const auto& node = nodes[id];
        if (!node.possible || node.extra > free[task.device] ||
            node.copy_ticks > max_tick - frame.now) continue;
        const Tick start = std::max(task.release, frame.now + node.copy_ticks);
        if (task.duration > max_tick - start) continue;
        const Tick end = start + task.duration;
        if (use_mask) {
            const auto next = mask | (std::uint64_t{1} << id);
            auto [entry, inserted] = earliest.emplace(next, end);
            if (!inserted && entry->second <= end) continue;
            entry->second = end;
            mask = next;
        }

        // The peak on the destination includes all copied inputs, workspace
        // and outputs; local inputs already consume space. Every other device
        // can only release memory during this step. Commit the net changes.
        ready.erase(it);
        for (const auto& edge : task.inputs) free[tasks[edge.producer].device] += edge.bytes;
        free[task.device] -= node.outputs;
        for (Id child : node.children)
            if (--nodes[child].pending == 0) ready.insert(rank[child]);
        order.push_back(id);
        stack.push_back({0, end});
    }
    throw TensorPolicyStall("tensor recovery found no serial just-in-time order; general feasibility unknown");
}

} // namespace

TensorSchedule schedule_tensors_resilient(const std::vector<TensorTask>& tasks,
                                         const std::vector<Device>& devices,
                                         Tick bandwidth, std::size_t state_budget) {
    try {
        return schedule_tensors(tasks, devices, bandwidth);
    } catch (const TensorPolicyStall&) {
        if (!state_budget) throw;
    }
    return serial_recovery(tasks, devices, bandwidth, state_budget);
}

} // namespace dag
