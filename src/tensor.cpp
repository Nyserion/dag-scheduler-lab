#include "dag/tensor.hpp"

#include <algorithm>
#include <functional>
#include <limits>
#include <queue>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace dag {
namespace {

using Id = std::size_t;

struct Edge {
    Id producer, consumer;
    Tick bytes;
};

struct TensorNode {
    std::vector<Id> outgoing;
    Id missing = 0;
    Tick launch_bytes = 0;
    bool released = false;
};

Tick finish_time(Tick start, Tick duration) {
    if (duration > std::numeric_limits<Tick>::max() - start)
        throw std::overflow_error("tensor schedule time overflow");
    return start + duration;
}

} // namespace

TensorSchedule schedule_tensors(const std::vector<TensorTask>& tasks,
                                const std::vector<Device>& devices,
                                Tick bandwidth) {
    if (devices.empty() || bandwidth <= 0)
        throw std::invalid_argument("no devices or non-positive bandwidth");
    for (const auto& d : devices)
        if (d.memory < 0 || !d.slots) throw std::invalid_argument("invalid device");

    const Id n = tasks.size();
    std::vector<TensorNode> nodes(n);
    std::vector<Edge> edges;
    std::vector<std::pair<Tick, Id>> arrivals;
    arrivals.reserve(n);
    for (Id i = 0; i < n; ++i) {
        const auto& t = tasks[i];
        if (t.device >= devices.size() || t.duration <= 0 || t.workspace < 0 || t.release < 0)
            throw std::invalid_argument("invalid tensor task");
        arrivals.emplace_back(t.release, i);
        nodes[i].launch_bytes = t.workspace;
        nodes[i].missing = t.inputs.size();
        std::set<Id> seen;
        for (const auto& input : t.inputs) {
            if (input.producer >= n || input.bytes < 0 || !seen.insert(input.producer).second)
                throw std::invalid_argument("invalid tensor input");
            nodes[input.producer].outgoing.push_back(edges.size());
            edges.push_back({input.producer, i, input.bytes});
        }
    }

    {
        std::vector<Id> degree(n), order;
        for (Id i = 0; i < n; ++i) {
            degree[i] = nodes[i].missing;
            if (degree[i] == 0) order.push_back(i);
        }
        for (Id k = 0; k < order.size(); ++k)
            for (Id e : nodes[order[k]].outgoing)
                if (--degree[edges[e].consumer] == 0) order.push_back(edges[e].consumer);
        if (order.size() != n) throw std::invalid_argument("cycle in tensor graph");
    }

    for (Id i = 0; i < n; ++i) {
        const Tick cap = devices[tasks[i].device].memory;
        Tick& need = nodes[i].launch_bytes;
        if (need > cap) throw std::runtime_error("task workspace exceeds its device capacity");
        for (Id e : nodes[i].outgoing) {
            if (edges[e].bytes > cap - need)
                throw std::runtime_error("task workspace and outputs exceed device capacity");
            need += edges[e].bytes;
        }
    }

    std::sort(arrivals.begin(), arrivals.end());
    using Event = std::tuple<Tick, bool, Id>; // end time, is transfer, edge or task ID
    using CopyKey = std::tuple<Id, Id, Id>;  // consumer, producer, edge ID
    std::priority_queue<Event, std::vector<Event>, std::greater<Event>> ends;
    std::set<CopyKey> ready_copies;
    std::set<Id> ready_tasks;
    std::set<std::pair<Id, Id>> busy_links;
    auto free = devices;
    TensorSchedule schedule{std::vector<Placement>(n), {}, 0};
    auto input_ready = [&](Id consumer) {
        auto& node = nodes[consumer];
        if (--node.missing == 0 && node.released) ready_tasks.insert(consumer);
    };

    Id arrived = 0, completed = 0;
    while (completed < n) {
        if (ends.empty() && arrived == n)
            throw std::runtime_error("tensor scheduling policy stalled: insufficient free memory");
        Tick now;
        if (ends.empty()) now = arrivals[arrived].first;
        else if (arrived == n) now = std::get<0>(ends.top());
        else now = std::min(arrivals[arrived].first, std::get<0>(ends.top()));

        while (!ends.empty() && std::get<0>(ends.top()) == now) {
            const auto [time, is_copy, id] = ends.top();
            (void)time;
            ends.pop();
            if (is_copy) {
                const auto& edge = edges[id];
                Id src = tasks[edge.producer].device, dst = tasks[edge.consumer].device;
                busy_links.erase({src, dst});
                free[src].memory += edge.bytes;
                input_ready(edge.consumer);
            } else {
                const auto& task = tasks[id];
                auto& dev = free[task.device];
                ++completed;
                ++dev.slots;
                dev.memory += task.workspace;
                for (const auto& input : task.inputs) dev.memory += input.bytes;
                for (Id e : nodes[id].outgoing) {
                    const auto& edge = edges[e];
                    if (edge.bytes == 0 || task.device == tasks[edge.consumer].device)
                        input_ready(edge.consumer);
                    else
                        ready_copies.emplace(edge.consumer, id, e);
                }
            }
        }

        while (arrived < n && arrivals[arrived].first == now) {
            const Id i = arrivals[arrived++].second;
            nodes[i].released = true;
            if (nodes[i].missing == 0) ready_tasks.insert(i);
        }

        // Old or newly ready computations get first claim on memory, in ID
        // order. A task that does not fit never blocks other candidates.
        for (auto it = ready_tasks.begin(); it != ready_tasks.end();) {
            const Id i = *it;
            const auto& task = tasks[i];
            auto& dev = free[task.device];
            if (!dev.slots || nodes[i].launch_bytes > dev.memory) {
                ++it;
                continue;
            }
            const Tick end = finish_time(now, task.duration);
            --dev.slots;
            dev.memory -= nodes[i].launch_bytes;
            schedule.tasks[i] = {task.device, now, end};
            schedule.makespan = std::max(schedule.makespan, end);
            ends.emplace(end, false, i);
            it = ready_tasks.erase(it);
        }

        // An input may be prefetched before its consumer's release. Opposite
        // directions are independent links, not a single half-duplex bus.
        for (auto it = ready_copies.begin(); it != ready_copies.end();) {
            const auto [consumer, producer, e] = *it;
            const Id src = tasks[producer].device, dst = tasks[consumer].device;
            const Tick bytes = edges[e].bytes;
            if (bytes > free[dst].memory || !busy_links.insert({src, dst}).second) {
                ++it;
                continue;
            }
            const Tick duration = bytes / bandwidth + (bytes % bandwidth != 0);
            const Tick end = finish_time(now, duration);
            free[dst].memory -= bytes;
            schedule.transfers.push_back({producer, consumer, src, dst, now, end});
            ends.emplace(end, true, e);
            it = ready_copies.erase(it);
        }
    }
    return schedule;
}

} // namespace dag
