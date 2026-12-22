#include "dag/scheduler.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <iostream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using dag::Device;
using dag::Policy;
using dag::Schedule;
using dag::Task;
using dag::Tick;

struct Workload {
    std::vector<Task> tasks;
    std::vector<Device> devices;
};

enum class Family { chain, wide, fork_join, memory_skew, release_waves };

Workload make_workload(Family family, unsigned seed) {
    std::mt19937 rng(207711u + 1024u * static_cast<unsigned>(family) + seed);
    const auto draw = [&](unsigned bound) { return static_cast<unsigned>(rng() % bound); };
    Workload w{{}, {{12, 2}, {20, 2}}};
    const unsigned n = family == Family::fork_join ? 40 : 40 + draw(17);
    if (family == Family::memory_skew) w.devices = {{4, 3}, {8, 2}, {36, 1}};
    for (unsigned i = 0; i < n; ++i) {
        Task t{1 + Tick(draw(17)), Tick(draw(13)), 0, {}};
        if (family == Family::chain && i != 0) t.predecessors.push_back(i - 1);
        if (family == Family::fork_join) {
            const unsigned pos = i % 8;
            if (pos == 0 && i) t.predecessors.push_back(i - 1);
            if (pos >= 1 && pos <= 6) t.predecessors.push_back(i - pos);
            if (pos == 7) {
                for (unsigned j = i - 6; j < i; ++j) t.predecessors.push_back(j);
            }
        }
        if (family == Family::memory_skew || family == Family::release_waves) {
            for (unsigned j = 0; j < i; ++j) {
                if (draw(30) == 0) t.predecessors.push_back(j);
            }
        }
        if (family == Family::memory_skew) {
            t.memory = i % 4 == 0 ? 22 + Tick(draw(15)) : 1 + Tick(draw(8));
        }
        if (family == Family::release_waves) t.release = 31 * Tick(draw(6)) + draw(6);
        w.tasks.push_back(t);
    }
    // Task IDs are deliberately not topological; the generator has no library dependencies.
    std::vector<unsigned> id(n);
    std::iota(id.begin(), id.end(), 0);
    for (unsigned i = n; i > 1; --i) std::swap(id[i - 1], id[draw(i)]);
    auto tasks = w.tasks;
    for (unsigned i = 0; i < n; ++i) {
        auto& t = w.tasks[id[i]];
        t = tasks[i];
        for (auto& p : t.predecessors) p = id[p];
    }
    return w;
}

// Check active sets at all task starts (rather than reusing the library's event sweep).
bool feasible(const Workload& w, const Schedule& s) {
    if (w.tasks.size() != s.tasks.size()) return false;
    Tick last = 0;
    for (std::size_t i = 0; i < s.tasks.size(); ++i) {
        auto p = s.tasks[i];
        const auto& t = w.tasks[i];
        if (p.device >= w.devices.size() || p.start < t.release ||
            p.end <= p.start || p.end - p.start != t.duration) return false;
        for (auto pred : t.predecessors) if (s.tasks[pred].end > p.start) return false;
        Tick memory = 0;
        std::size_t count = 0;
        for (std::size_t j = 0; j < s.tasks.size(); ++j) {
            auto q = s.tasks[j];
            if (q.device == p.device && q.start <= p.start && p.start < q.end) {
                memory += w.tasks[j].memory;
                ++count;
            }
        }
        if (memory > w.devices[p.device].memory || count > w.devices[p.device].slots)
            return false;
        last = std::max(last, p.end);
    }
    return s.makespan == last;
}

void require(bool cond, const std::string& what) {
    if (!cond) throw std::runtime_error(what);
}

void check_invalid() {
    const std::vector<Workload> malformed = {
        {{{2, 1, 0, {1}}, {1, 1, 0, {0}}}, {{3, 2}}}, // cycle
        {{{2, 1, 0, {0}}}, {{3, 2}}},
        {{{2, 1, 0, {7}}}, {{3, 2}}},
        {{{1, 1, 0, {}}, {1, 1, 0, {0, 0}}}, {{3, 2}}},
        {{{0, 1, 0, {}}}, {{3, 2}}},
        {{{1, -1, 0, {}}}, {{3, 2}}},
        {{{1, 1, -1, {}}}, {{3, 2}}},
        {{{1, 4, 0, {}}}, {{3, 2}}},
        {{{1, 1, 0, {}}}, {}},
        {{{1, 1, 0, {}}}, {{3, 0}}},
        {{{1, 1, 0, {}}}, {{-1, 2}}}
    };
    for (const auto& w : malformed) {
        for (auto policy : {Policy::fifo, Policy::critical_path}) {
            bool rejected = false;
            try { (void)dag::schedule(w.tasks, w.devices, policy); }
            catch (const std::invalid_argument&) { rejected = true; }
            require(rejected, "malformed input accepted");
        }
        require(!dag::validate(w.tasks, w.devices, {}).empty(), "malformed graph validated");
    }
    Workload probe{{{3, 2, 0, {}}, {3, 2, 0, {}}}, {{3, 2}}};
    Schedule bad{{{0, 0, 3}, {0, 0, 3}}, 3}, good{{{0, 0, 3}, {0, 3, 6}}, 6};
    require(!feasible(probe, bad) && !dag::validate(probe.tasks, probe.devices, bad).empty(),
            "overlapping memory not detected");
    require(feasible(probe, good) && dag::validate(probe.tasks, probe.devices, good).empty(),
            "back-to-back reuse rejected");
    std::cout << "malformed=" << malformed.size() << ", policies=2, validator=pass\n";
}
} // namespace

int main() {
    try {
        check_invalid();
        constexpr unsigned seeds = 32;
        const std::array<const char*, 5> names{"chain", "wide", "fork_join", "memory_skew", "release_waves"};
        std::cout << "family seeds fifo_ticks critical_ticks W T L\n";
        std::array<long long, 2> micros{};
        for (unsigned f = 0; f < names.size(); ++f) {
            Tick fifo_sum = 0, cp_sum = 0;
            unsigned wins = 0, ties = 0, losses = 0;
            for (unsigned k = 0; k < seeds; ++k) {
                auto w = make_workload(static_cast<Family>(f), k);
                std::array<Tick, 2> scores{};
                for (unsigned trial = 0; trial < 2; ++trial) {
                    unsigned alg = (k + trial) % 2;
                    auto start = std::chrono::steady_clock::now();
                    auto s = dag::schedule(w.tasks, w.devices, alg == 0 ? Policy::fifo : Policy::critical_path);
                    micros[alg] += std::chrono::duration_cast<std::chrono::microseconds>(
                        std::chrono::steady_clock::now() - start).count();
                    require(feasible(w, s) && dag::validate(w.tasks, w.devices, s).empty(),
                            std::string(names[f]) + " invalid schedule, seed=" + std::to_string(k));
                    scores[alg] = s.makespan;
                }
                fifo_sum += scores[0];
                cp_sum += scores[1];
                wins += scores[1] < scores[0];
                ties += scores[1] == scores[0];
                losses += scores[1] > scores[0];
                if (f == 0) {
                    Tick exact = 0;
                    for (const auto& t : w.tasks) exact += t.duration;
                    require(scores[0] == exact && scores[1] == exact, "chain optimality failed");
                }
            }
            std::cout << names[f] << ' ' << seeds << ' ' << fifo_sum << ' ' << cp_sum
                      << ' ' << wins << ' ' << ties << ' ' << losses << '\n';
        }
        std::cout << "scheduler_only_us fifo=" << micros[0] << " critical=" << micros[1] << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
