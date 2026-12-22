#include "dag/tensor.hpp"

#include <algorithm>
#include <iostream>
#include <limits>
#include <map>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {
using dag::Device;
using dag::TensorSchedule;
using dag::TensorTask;
using dag::Tick;
using dag::Transfer;
using Id = std::size_t;
using Edge = std::pair<Id, Id>;
struct Fixture {
    std::vector<TensorTask> tasks;
    std::vector<Device> devices;
    Tick bandwidth;
};

void require(bool ok, const std::string& what) {
    if (!ok) throw std::runtime_error(what);
}

Tick transfer_time(Tick bytes, Tick bandwidth) {
    return bytes / bandwidth + (bytes % bandwidth != 0);
}

// The oracle only inspects a finished trace. It does not share a dispatch loop,
// free-memory counter or event queue with the implementation being tested.
std::string invalid(const Fixture& f, const TensorSchedule& trace) {
    if (f.bandwidth <= 0 || f.devices.empty()) return "resource description";
    const auto n = f.tasks.size();
    if (trace.tasks.size() != n) return "placement count";
    std::map<Edge, Tick> edges;
    struct Delta {
        Tick t;
        bool start;
        Tick memory;
        Id slots;
    };
    std::vector<std::vector<Delta>> load(f.devices.size());
    auto reserve = [&](Id dev, Tick begin, Tick end, Tick memory, Id slots) {
        if ((memory != 0 || slots != 0) && begin < end) {
            load.at(dev).push_back({begin, true, memory, slots});
            load.at(dev).push_back({end, false, memory, slots});
        }
    };
    Tick finish = 0;
    for (Id i = 0; i < n; ++i) {
        const auto& task = f.tasks[i];
        const auto p = trace.tasks[i];
        if (p.device >= f.devices.size() || p.device != task.device ||
            task.duration <= 0 || task.workspace < 0 || task.release < 0 ||
            p.start < task.release || p.end <= p.start || p.end - p.start != task.duration)
            return "compute placement";
        for (auto in : task.inputs) {
            if (in.producer >= n || in.producer == i || in.bytes < 0 ||
                !edges.emplace(Edge{in.producer, i}, in.bytes).second) return "input edge";
        }
        reserve(p.device, p.start, p.end, task.workspace, 1);
        finish = std::max(finish, p.end);
    }
    if (finish != trace.makespan) return "makespan";
    std::map<Edge, Transfer> copies;
    std::map<Edge, std::vector<std::pair<Tick, Tick>>> links;
    for (auto x : trace.transfers) {
        Edge key{x.producer, x.consumer};
        const auto it = edges.find(key);
        if (it == edges.end() || it->second == 0 || x.source == x.destination ||
            !copies.emplace(key, x).second) return "unneeded or duplicate copy";
        auto p = trace.tasks[x.producer], c = trace.tasks[x.consumer];
        if (x.source != p.device || x.destination != c.device || x.start < p.end ||
            x.end <= x.start || x.end > c.start ||
            x.end - x.start != transfer_time(it->second, f.bandwidth))
            return "copy placement";
        links[{x.source, x.destination}].push_back({x.start, x.end});
    }
    for (const auto& e : edges) {
        auto p = trace.tasks[e.first.first], c = trace.tasks[e.first.second];
        if (p.end > c.start) return "dependency";
        if (p.device == c.device) {
            reserve(p.device, p.start, c.end, e.second, 0);
        } else if (e.second > 0) {
            auto it = copies.find(e.first);
            if (it == copies.end()) return "missing copy";
            reserve(p.device, p.start, it->second.end, e.second, 0);
            reserve(c.device, it->second.start, c.end, e.second, 0);
        }
    }
    for (auto& link : links) {
        auto& spans = link.second;
        std::sort(spans.begin(), spans.end());
        for (Id i = 1; i < spans.size(); ++i) {
            if (spans[i-1].second > spans[i].first) return "link overlap";
        }
    }
    for (Id d = 0; d < f.devices.size(); ++d) {
        auto& events = load[d];
        if (f.devices[d].memory < 0 || f.devices[d].slots == 0) return "device";
        std::sort(events.begin(), events.end(), [](auto a, auto b) {
            return std::tie(a.t, a.start) < std::tie(b.t, b.start);
        });
        Tick used = 0;
        Id slots = 0;
        for (auto e : events) {
            if (e.start) {
                if (e.memory > f.devices[d].memory - used) return "memory capacity";
                if (e.slots > f.devices[d].slots - slots) return "slot capacity";
                used += e.memory;
                slots += e.slots;
            } else {
                if (e.memory > used || e.slots > slots) return "invalid release";
                used -= e.memory;
                slots -= e.slots;
            }
        }
        if (slots || used) return "unreleased resources";
    }
    return {};
}

void verify(const Fixture& f, const TensorSchedule& trace, const std::string& name) {
    auto problem = invalid(f, trace);
    require(problem.empty(), name + ": " + problem);
}

TensorSchedule run(const Fixture& f) {
    return dag::schedule_tensors(f.tasks, f.devices, f.bandwidth);
}

void check_oracle() {
    Fixture f{{{2, 2, 0, 0, {}}, {2, 3, 0, 1, {{0, 4}}}, {3, 1, 0, 0, {{0, 3}}}},
              {{12, 2}, {12, 2}}, 2};
    TensorSchedule good{{{0, 0, 2}, {1, 4, 6}, {0, 2, 5}}, {{0, 1, 0, 1, 2, 4}}, 6};
    verify(f, good, "half-open reuse");
    auto rejects = [&](auto modify, const std::string& goal) {
        auto a = f;
        auto b = good;
        modify(a, b);
        require(invalid(a, b) == goal, "oracle failed to detect " + goal);
    };
    rejects([](auto&, auto& s) { s.tasks.pop_back(); }, "placement count");
    rejects([](auto&, auto& s) { ++s.makespan; }, "makespan");
    rejects([](auto& a, auto&) { a.tasks[0].release = 1; }, "compute placement");
    rejects([](auto&, auto& s) { s.tasks[2] = {0, 1, 4}; }, "dependency");
    rejects([](auto&, auto& s) { s.transfers.clear(); }, "missing copy");
    rejects([](auto&, auto& s) { s.transfers.push_back(s.transfers[0]); }, "unneeded or duplicate copy");
    rejects([](auto&, auto& s) { --s.transfers[0].end; }, "copy placement");
    rejects([](auto&, auto& s) { s.transfers[0].producer = 100; }, "unneeded or duplicate copy");
    rejects([](auto& a, auto&) { a.devices[0].memory = 8; }, "memory capacity");  // output starts before producer finishes
    rejects([](auto& a, auto&) { a.devices[1].memory = 6; }, "memory capacity");  // input through consumer finish

    auto occupying = [&](Id d, Tick begin, Tick demand, const std::string& why) {
        auto a = f;
        auto b = good;
        a.tasks.push_back({1, demand, 0, d, {}});
        b.tasks.push_back({d, begin, begin + 1});
        require(invalid(a, b) == "memory capacity", why);
    };
    occupying(0, 3, 5, "remote source freed before copy end");  // local 3 + remote 4 + workspace 1
    occupying(1, 3, 9, "destination not reserved at copy start");
    occupying(0, 4, 9, "local input freed before consumer end");
    auto a = f;
    auto b = good;
    a.tasks.push_back({1, 5, 0, 0, {}});
    b.tasks.push_back({0, 4, 5});
    verify(a, b, "remote source may release at copy end");

    Fixture serial{{{1, 0, 0, 0, {}}, {1, 0, 0, 0, {}},
                    {1, 0, 0, 1, {{0, 2}}}, {1, 0, 0, 1, {{1, 2}}}},
                   {{8, 2}, {8, 2}}, 1};
    TensorSchedule parallel{{{0, 0, 1}, {0, 0, 1}, {1, 3, 4}, {1, 3, 4}},
                            {{0, 2, 0, 1, 1, 3}, {1, 3, 0, 1, 1, 3}}, 4};
    require(invalid(serial, parallel) == "link overlap", "copy serialization oracle");
    auto duplex = serial;
    auto legal = parallel;
    duplex.tasks[1].device = legal.tasks[1].device = 1;
    duplex.tasks[3].device = legal.tasks[3].device = 0;
    legal.transfers[1].source = 1;
    legal.transfers[1].destination = 0;
    verify(duplex, legal, "full duplex links");
    duplex.devices[0].slots = 1;
    duplex.tasks.push_back({1, 0, 0, 0, {}});
    legal.tasks.push_back({0, 0, 1});
    require(invalid(duplex, legal) == "slot capacity", "compute concurrency oracle");
    std::cout << "oracle negative and half-open controls: pass\n";
}

void fixed() {
    const Fixture empty{{}, {{0, 1}}, 1};
    auto empty_result = run(empty);
    verify(empty, empty_result, "empty");
    const Fixture remote{{{3, 1, 9, 0, {}}, {1, 1, 0, 1, {{0, 5}}}}, {{6, 1}, {6, 1}}, 2};
    auto r = run(remote);
    verify(remote, r, "released producer and rounded copy");
    require(r.makespan == 16 && r.transfers.size() == 1, "simple remote makespan");
    const Fixture local{{{2, 1, 0, 0, {}}, {1, 1, 0, 0, {{0, 7}}}}, {{8, 1}}, 1};
    auto l = run(local);
    verify(local, l, "local edge");
    require(l.makespan == 3 && l.transfers.empty(), "simple local makespan");
    const Fixture zero{{{2, 0, 0, 1, {}}, {1, 0, 0, 0, {{0, 0}}}}, {{0, 1}, {0, 1}}, 2};
    auto z = run(zero);
    verify(zero, z, "zero byte dependency");
    require(z.makespan == 3 && z.transfers.empty(), "zero byte transfer should not exist");
    const Fixture fan{{{2, 1, 0, 0, {}}, {2, 2, 1, 1, {{0, 5}}},
                       {1, 3, 2, 0, {{0, 3}}}, {2, 1, 0, 1, {{1, 4}, {2, 3}}}},
                      {{20, 2}, {24, 2}}, 3};
    verify(fan, run(fan), "mixed local/remote fan-out and join");

    const Fixture prefetch{{{1, 0, 0, 0, {}}, {2, 0, 100, 1, {{0, 5}}}}, {{5, 1}, {5, 1}}, 2};
    auto prefetched = run(prefetch);
    verify(prefetch, prefetched, "prefetch before release");
    require(prefetched.transfers.size() == 1 && prefetched.transfers[0].end == 4 &&
            prefetched.makespan == 102, "prefetch timing");
    const Tick limit = std::numeric_limits<Tick>::max();
    const Fixture boundary{{{1, 0, 0, 0, {}}, {1, 0, 0, 1, {{0, limit}}}},
                           {{limit, 1}, {limit, 1}}, limit};
    auto large = run(boundary);
    verify(boundary, large, "large byte count without ceil overflow");
    require(large.makespan == 3, "large byte count");
    const Fixture last_tick{{{1, 0, limit - 1, 0, {}}}, {{0, 1}}, 1};
    auto last = run(last_tick);
    verify(last_tick, last, "last representable tick");
    require(last.makespan == limit, "last tick was overshot");
    const Fixture overflow{{{2, 0, limit - 1, 0, {}}}, {{0, 1}}, 1};
    bool overflowed = false;
    try { (void)run(overflow); }
    catch (const std::overflow_error&) { overflowed = true; }
    require(overflowed, "unrepresentable end time must throw overflow_error");

    auto bad = remote;
    bad.tasks[0].inputs = {{1, 1}};
    auto bad_producer = remote;
    bad_producer.tasks[1].inputs = {{7, 1}};
    auto duplicate = remote;
    duplicate.tasks[1].inputs.push_back({0, 4});
    auto wrong_device = remote;
    wrong_device.tasks[0].device = 3;
    auto zero_bw = remote;
    zero_bw.bandwidth = 0;
    auto negative = remote;
    negative.tasks[1].inputs[0].bytes = -1;
    for (const auto& invalid_input : {bad, bad_producer, duplicate, wrong_device, zero_bw, negative}) {
        bool rejected = false;
        try { (void)run(invalid_input); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "invalid graph/parameter must be rejected");
    }
    std::cout << "fixed legal=8 invalid_input=6 overflow=1: pass\n";
}

Fixture random_generous(unsigned seed, unsigned device_count) {
    std::mt19937 rng(104729u + 3u * seed + 1009u * device_count);
    const unsigned n = 8 + rng() % 17;
    Fixture f{{}, {}, 1 + Tick(rng() % 5)};
    for (unsigned i = 0; i < device_count; ++i) {
        f.devices.push_back({100000, 1u + rng() % 3});
    }
    for (unsigned i = 0; i < n; ++i) {
        TensorTask task{1 + Tick(rng() % 9), Tick(rng() % 9), Tick(rng() % 15),
                        rng() % device_count, {}};
        for (unsigned j = 0; j < i; ++j) {
            if (rng() % 7 == 0) task.inputs.push_back({j, Tick(rng() % 13)});
        }
        f.tasks.push_back(task);
    }
    // Remap IDs to exercise edges in both numeric directions.
    std::vector<Id> ids(n);
    std::iota(ids.begin(), ids.end(), 0);
    for (unsigned i = n; i > 1; --i) std::swap(ids[i - 1], ids[rng() % i]);
    auto old = f.tasks;
    for (Id i = 0; i < n; ++i) {
        auto& task = f.tasks[ids[i]];
        task = old[i];
        for (auto& input : task.inputs) input.producer = ids[input.producer];
    }
    return f;
}

// Independent pairs in opposing directions; one complete pair at a time always
// fits. Build that legal witness before invoking any heuristic on the same input.
std::pair<Fixture, TensorSchedule> tight(unsigned seed) {
    std::mt19937 rng(888991u + seed);
    Fixture f{{}, {{10, 2}, {10, 2}}, 2};
    TensorSchedule witness;
    const Id pairs = 3 + rng() % 5;
    f.tasks.resize(2 * pairs);
    witness.tasks.resize(2 * pairs);
    for (Id i = 0; i < pairs; ++i) {
        Id j = pairs + i, src = i % 2, dst = 1 - src;
        Tick bytes = 3 + rng() % 3;
        f.tasks[i] = {1 + Tick(rng() % 5), 1 + Tick(rng() % 4), Tick(rng() % 4), src, {}};
        f.tasks[j] = {1 + Tick(rng() % 5), 1 + Tick(rng() % 4), 0, dst, {{i, bytes}}};
        Tick start = std::max(witness.makespan, f.tasks[i].release);
        Tick ready = start + f.tasks[i].duration;
        Tick arrived = ready + transfer_time(bytes, f.bandwidth);
        Tick end = arrived + f.tasks[j].duration;
        witness.tasks[i] = {src, start, ready};
        witness.transfers.push_back({i, j, src, dst, ready, arrived});
        witness.tasks[j] = {dst, arrived, end};
        witness.makespan = end;
    }
    return {f, witness};
}

void matrix() {
    for (unsigned devices : {1u, 2u, 3u, 4u}) {
        std::size_t copies = 0;
        Tick sum = 0;
        for (unsigned seed = 0; seed < 32; ++seed) {
            auto f = random_generous(seed, devices);
            auto trace = run(f);
            verify(f, trace, "generous devices=" + std::to_string(devices) +
                              " seed=" + std::to_string(seed));
            copies += trace.transfers.size();
            sum += trace.makespan;
        }
        std::cout << "generous devices=" << devices << " verified=32 transfers=" << copies
                  << " sum_makespan=" << sum << '\n';
    }
    unsigned success = 0, stalled = 0;
    std::vector<unsigned> stall_seeds;
    for (unsigned seed = 0; seed < 64; ++seed) {
        auto [f, witness] = tight(seed);
        verify(f, witness, "feasibility witness");
        TensorSchedule result;
        try { result = run(f); }
        catch (const std::runtime_error& e) {
            if (std::string(e.what()).find("policy stalled") == std::string::npos) throw;
            stall_seeds.push_back(seed);
            ++stalled;
            continue;
        }
        verify(f, result, "tight seed=" + std::to_string(seed));
        ++success;
    }
    std::cout << "tight witness_feasible=64 heuristic_completed=" << success
              << " heuristic_stalls=" << stalled << " stall_seeds:";
    for (auto s : stall_seeds) std::cout << ' ' << s;
    std::cout << '\n';
}
}  // namespace

int main() {
    try {
        check_oracle();
        fixed();
        matrix();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
