#include "dag/online.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace dag {

OnlineScheduler::OnlineScheduler(const std::vector<Device>& devices) : free_(devices) {
    if (devices.empty()) throw std::invalid_argument("no devices");
    for (const auto& device : devices) {
        if (!device.slots || device.memory < 0) throw std::invalid_argument("invalid device");
        max_memory_ = std::max(max_memory_, device.memory);
    }
}

Tick OnlineScheduler::check(Tick t, const std::vector<Arrival>& batch) const {
    if (sealed_) throw std::logic_error("admissions are closed");
    if (t < now_) throw std::invalid_argument("arrival before current time");
    const auto base = size();
    if (batch.size() > nodes_.max_size() - base) throw std::length_error("too many tasks");
    const auto limit = base + batch.size();
    const auto max_tick = std::numeric_limits<Tick>::max();
    Tick sum = total_duration_;
    std::vector<std::vector<std::size_t>> children(batch.size());
    std::vector<std::size_t> indegree(batch.size(), 0);
    std::vector<std::size_t> roots;

    for (std::size_t i = 0; i < batch.size(); ++i) {
        const auto& task = batch[i];
        if (task.duration <= 0 || task.memory < 0 || task.memory > max_memory_)
            throw std::invalid_argument("invalid duration or memory");
        if (sum > max_tick - task.duration) throw std::invalid_argument("time overflow");
        sum += task.duration;
        auto refs = task.predecessors;
        std::sort(refs.begin(), refs.end());
        if (std::adjacent_find(refs.begin(), refs.end()) != refs.end())
            throw std::invalid_argument("duplicate dependency");
        for (const auto p : refs) {
            if (p >= limit) throw std::invalid_argument("dependency outside admitted prefix");
            if (p >= base) {
                children[p - base].push_back(i);
                ++indegree[i];
            }
        }
        if (!indegree[i]) roots.push_back(i);
    }

    // Same conservative time domain as the offline evaluator: reserve room
    // to serialize all accepted durations after the latest nonempty arrival.
    if (!batch.empty() && t >= max_tick - sum) throw std::invalid_argument("time overflow");
    for (std::size_t i = 0; i < roots.size(); ++i)
        for (const auto child : children[roots[i]])
            if (--indegree[child] == 0) roots.push_back(child);
    if (roots.size() != batch.size()) throw std::invalid_argument("cycle in arrival batch");
    return sum;
}

void OnlineScheduler::complete() {
    while (!ends_.empty() && ends_.top().first == now_) {
        const auto id = ends_.top().second;
        ends_.pop();
        auto& n = nodes_[id];
        n.done = true;
        auto& free = free_[n.where->device];
        ++free.slots;
        free.memory += n.memory;
        for (const auto child : n.successors)
            if (--nodes_[child].pending == 0) ready_.insert(child);
    }
}

void OnlineScheduler::dispatch() {
    for (auto it = ready_.begin(); it != ready_.end();) {
        auto& n = nodes_[*it];
        auto best = free_.size();
        for (std::size_t d = 0; d < free_.size(); ++d) {
            if (!free_[d].slots || free_[d].memory < n.memory) continue;
            if (best == free_.size() || free_[d].memory < free_[best].memory)
                best = d;
        }
        if (best == free_.size()) {
            ++it;
            continue;
        }
        --free_[best].slots;
        free_[best].memory -= n.memory;
        const Tick end = now_ + n.duration;
        n.where = Placement{best, now_, end};
        makespan_ = std::max(makespan_, end);
        ends_.emplace(end, *it);
        it = ready_.erase(it);
    }
}

void OnlineScheduler::admit(Tick t, const std::vector<Arrival>& batch) {
    const Tick sum = check(t, batch);
    while (!ends_.empty() && ends_.top().first < t) {
        now_ = ends_.top().first;
        complete();
        dispatch();
    }
    now_ = t;
    complete();
    const auto base = size();
    for (const auto& a : batch)
        nodes_.push_back({a.duration, a.memory, {}, 0, std::nullopt, false});
    for (std::size_t i = 0; i < batch.size(); ++i) {
        const auto id = base + i;
        for (const auto p : batch[i].predecessors) {
            if (nodes_[p].done) continue;
            nodes_[p].successors.push_back(id);
            ++nodes_[id].pending;
        }
        if (!nodes_[id].pending) ready_.insert(id);
    }
    total_duration_ = sum;
    dispatch();
}

std::optional<Placement> OnlineScheduler::placement(std::size_t id) const {
    return nodes_.at(id).where;
}

Schedule OnlineScheduler::finish() {
    while (!ends_.empty()) {
        now_ = ends_.top().first;
        complete();
        dispatch();
    }
    sealed_ = true;
    Schedule result{{}, makespan_};
    result.tasks.reserve(size());
    for (const auto& n : nodes_) {
        if (!n.done) throw std::logic_error("scheduler stalled");
        result.tasks.push_back(*n.where);
    }
    return result;
}

} // namespace dag
