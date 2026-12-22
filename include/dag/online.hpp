#pragma once

#include "dag/scheduler.hpp"

#include <functional>
#include <optional>
#include <queue>
#include <set>
#include <utility>

namespace dag {

// Dependencies are global zero-based IDs. A batch occupies consecutive IDs
// beginning at size(); forward references within that batch are allowed.
struct Arrival {
    Tick duration;
    Tick memory;
    std::vector<std::size_t> predecessors;
};

class OnlineScheduler {
public:
    explicit OnlineScheduler(const std::vector<Device>& devices);

    // At t, complete running work, add the whole batch, then dispatch.
    // Calls at equal timestamps are ordered: previous starts stay committed.
    // An empty batch advances the clock. Invalid input does not advance it.
    void admit(Tick t, const std::vector<Arrival>& batch);
    std::size_t size() const { return nodes_.size(); }
    Tick now() const { return now_; }
    std::optional<Placement> placement(std::size_t id) const;

    // Drain admitted work and seal admissions. Repeated calls are allowed.
    Schedule finish();

private:
    struct Node {
        Tick duration, memory;
        std::vector<std::size_t> successors;
        std::size_t pending = 0;
        std::optional<Placement> where;
        bool done = false;
    };

    using End = std::pair<Tick, std::size_t>;
    std::vector<Device> free_;
    std::vector<Node> nodes_;
    std::priority_queue<End, std::vector<End>, std::greater<End>> ends_;
    std::set<std::size_t> ready_;
    Tick now_ = 0, total_duration_ = 0, max_memory_ = 0, makespan_ = 0;
    bool sealed_ = false;

    Tick check(Tick t, const std::vector<Arrival>& batch) const;
    void complete();
    void dispatch();
};

} // namespace dag
