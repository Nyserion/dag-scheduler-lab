#include "dag/tensor_resilient.hpp"

#include <optional>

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

// Use the release suite's graph builders and independent interval oracle above.
// The additional seed blocks and families are fixed, not selected by outcome.
using WitnessCase = std::pair<Fixture, TensorSchedule>;

WitnessCase relabel(WitnessCase input, unsigned seed) {
    auto& [f, trace] = input;
    std::vector<Id> permutation(f.tasks.size());
    std::iota(permutation.begin(), permutation.end(), 0);
    std::mt19937 rng(54239u + seed);
    for (Id i = permutation.size(); i > 1; --i)
        std::swap(permutation[i - 1], permutation[rng() % i]);
    auto tasks = f.tasks;
    auto slots = trace.tasks;
    for (Id i = 0; i < permutation.size(); ++i) {
        Id j = permutation[i];
        f.tasks[j] = tasks[i];
        for (auto& dep : f.tasks[j].inputs) dep.producer = permutation[dep.producer];
        trace.tasks[j] = slots[i];
    }
    for (auto& t : trace.transfers) {
        t.producer = permutation[t.producer];
        t.consumer = permutation[t.consumer];
    }
    return input;
}

WitnessCase diamonds(unsigned seed) {
    std::mt19937 rng(seed);
    const Id cards = 2 + rng() % 3, groups = 2 + rng() % 5;
    Fixture f{{}, {}, 1 + Tick(rng() % 4)};
    for (Id i = 0; i < cards; ++i) f.devices.push_back({0, 1 + rng() % 3});
    for (Id i = 0; i < groups; ++i) {
        const Id root = 4 * i;
        for (Id j = 0; j < 4; ++j) {
            TensorTask t{1 + Tick(rng() % 6), Tick(rng() % 5), Tick(rng() % 9),
                         rng() % cards, {}};
            if (j == 1 || j == 2) t.inputs.push_back({root, Tick(rng() % 8)});
            if (j == 3) {
                t.inputs.push_back({root + 1, Tick(rng() % 8)});
                t.inputs.push_back({root + 2, Tick(rng() % 8)});
            }
            f.tasks.push_back(t);
        }
    }

    // Build an independent, deliberately slow serial witness: copy incoming
    // tensors just before each kernel. Size each device to the witness's peaks.
    TensorSchedule witness;
    std::vector<Tick> live(cards);
    std::vector<Tick> outputs(f.tasks.size());
    for (auto& t : f.tasks)
        for (auto in : t.inputs) outputs[in.producer] += in.bytes;
    auto reserve = [&](Id d, Tick b) {
        live[d] += b;
        f.devices[d].memory = std::max(f.devices[d].memory, live[d]);
    };
    Tick now = 0;
    for (Id i = 0; i < f.tasks.size(); ++i) {
        const auto& t = f.tasks[i];
        for (auto in : t.inputs) {
            Id src = f.tasks[in.producer].device;
            if (in.bytes && src != t.device) {
                reserve(t.device, in.bytes);
                Tick end = now + transfer_time(in.bytes, f.bandwidth);
                witness.transfers.push_back({in.producer, i, src, t.device, now, end});
                live[src] -= in.bytes;
                now = end;
            }
        }
        now = std::max(now, t.release);
        reserve(t.device, t.workspace + outputs[i]);
        witness.tasks.push_back({t.device, now, now + t.duration});
        now += t.duration;
        live[t.device] -= t.workspace;
        for (auto in : t.inputs) live[t.device] -= in.bytes;
    }
    witness.makespan = now;
    return relabel({f, witness}, seed);
}

bool identical(const TensorSchedule& a, const TensorSchedule& b) {
    if (a.makespan != b.makespan || a.tasks.size() != b.tasks.size() ||
        a.transfers.size() != b.transfers.size()) return false;
    for (Id i = 0; i < a.tasks.size(); ++i) {
        auto p = a.tasks[i], q = b.tasks[i];
        if (std::tie(p.device, p.start, p.end) != std::tie(q.device, q.start, q.end))
            return false;
    }
    for (Id i = 0; i < a.transfers.size(); ++i) {
        auto x = a.transfers[i], y = b.transfers[i];
        if (std::tie(x.producer, x.consumer, x.source, x.destination, x.start, x.end) !=
            std::tie(y.producer, y.consumer, y.source, y.destination, y.start, y.end))
            return false;
    }
    return true;
}

TensorSchedule recovered(const Fixture& f, Id budget = 10000) {
    return dag::schedule_tensors_resilient(f.tasks, f.devices, f.bandwidth, budget);
}

// Only expected policy/search exhaustion counts as unsolved. Invalid arguments,
// arithmetic errors and malformed traces are hard failures, not hidden misses.
template<class Fn>
std::optional<TensorSchedule> try_policy(Fn fn) {
    try { return fn(); }
    catch (const dag::TensorPolicyStall&) { return std::nullopt; }
}

struct Totals {
    std::string name;
    explicit Totals(std::string group) : name(std::move(group)) {}
    unsigned samples = 0, baseline = 0, resilient = 0;
    Tick joint_original = 0, joint_resilient = 0, recovered_only = 0;
    std::vector<unsigned> missed_old, missed_new;

    void check(const Fixture& f, unsigned key) {
        const std::string label = name + " case=" + std::to_string(key);
        auto a = try_policy([&]{ return run(f); });
        auto b = try_policy([&]{ return recovered(f); });
        auto c = try_policy([&]{ return recovered(f); });
        require(b.has_value() == c.has_value(), label + ": inconsistent recovery outcome");
        if (b) {
            verify(f, *b, label);
            require(identical(*b, *c), label + ": nondeterministic trace");
            ++resilient;
        } else missed_new.push_back(key);
        if (a) {
            verify(f, *a, label + " baseline");
            require(b && identical(*a, *b), label + ": greedy success trace changed");
            joint_original += a->makespan;
            joint_resilient += b->makespan;
            ++baseline;
        } else {
            missed_old.push_back(key);
            if (b) recovered_only += b->makespan;
        }
        ++samples;
    }

    void print() const {
        std::cout << name << " N=" << samples << " baseline=" << baseline
                  << " resilient=" << resilient << " recovered=" << resilient - baseline
                  << " joint_makespan=" << joint_original << "/" << joint_resilient
                  << " recovered_only_makespan=" << recovered_only << " baseline_misses=";
        for (auto k : missed_old) std::cout << k << ',';
        std::cout << " resilient_misses=";
        for (auto k : missed_new) std::cout << k << ',';
        std::cout << '\n';
    }
};

void controls() {
    const Fixture counter{{{1, 0, 0, 0, {}}, {1, 0, 0, 1, {}},
                           {1, 0, 0, 1, {{0, 4}}}, {1, 0, 0, 0, {{1, 4}}}},
                          {{4, 1}, {4, 1}}, 4};
    require(!try_policy([&]{ return run(counter); }), "opposite roots should pin both cards");
    require(!try_policy([&]{ return recovered(counter, 0); }), "zero budget recovered stall");
    require(!try_policy([&]{ return recovered(counter, 1); }), "one state completed four kernels");
    auto s = recovered(counter);
    verify(counter, s, "opposite roots");
    auto good = counter;
    for (auto& d : good.devices) d.memory = 32;
    require(identical(run(good), recovered(good, 0)), "zero budget changed greedy success");
    // A third-party witness can require a prefetch before the consumer is
    // otherwise ready. Serialized just-in-time copies need not find it.
    auto prefetch = counter;
    prefetch.devices.push_back({8, 1});
    prefetch.devices.push_back({4, 1});
    prefetch.tasks.push_back({1, 0, 0, 2, {}});
    prefetch.tasks.push_back({1, 7, 0, 2, {{4, 0}}});
    prefetch.tasks.push_back({1, 0, 0, 3, {{4, 4}, {5, 0}}});
    TensorSchedule w{{{0,0,1}, {1,3,4}, {1,2,3}, {0,5,6},
                      {2,0,1}, {2,2,3}, {3,3,4}},
                     {{0,2,0,1,1,2}, {1,3,1,0,4,5}, {4,6,2,3,1,2}}, 6};
    verify(prefetch, w, "requires early prefetch on separate cards");
    auto early = try_policy([&]{ return recovered(prefetch); });
    if (early) verify(prefetch, *early, "early prefetch candidate");

    std::cout << "early-prefetch witness=valid candidate="
              << (early ? "completed" : "stalled") << '\n';
    for (Id n : {64u, 65u}) {
        auto padded = counter;
        padded.tasks.push_back({1, 0, 0, 0, {{2, 0}, {3, 0}}});
        while (padded.tasks.size() < n)
            padded.tasks.push_back({1, 0, 0, 0, {{padded.tasks.size() - 1, 0}}});
        require(!try_policy([&]{ return run(padded); }), "padded counterexample did not stall");
        verify(padded, recovered(padded), "capacity recovery across mask width");
    }
    auto impossible = good;
    impossible.tasks[0].workspace = 1000;
    bool capacity_rejected = false;
    try { (void)recovered(impossible); }
    catch (const dag::TensorPolicyStall&) {
        throw std::runtime_error("intrinsically oversized kernel was misclassified as policy stall");
    } catch (const std::runtime_error&) { capacity_rejected = true; }
    require(capacity_rejected, "intrinsically oversized kernel not rejected");
    // Structural errors and arithmetic overflow must not be swallowed by fallback.
    auto bad = counter;
    bad.tasks[0].inputs.push_back({2, 0});
    bool rejected = false;
    try { (void)recovered(bad); } catch (const std::invalid_argument&) { rejected = true; }
    require(rejected, "cycle was not rejected");
    Fixture overflow{{{2, 0, std::numeric_limits<Tick>::max() - 1, 0, {}}}, {{0, 1}}, 1};
    rejected = false;
    try { (void)recovered(overflow); } catch (const std::overflow_error&) { rejected = true; }
    require(rejected, "overflow was masked");
}

void matrix() {
    Totals generous{"generous"}, previous{"tight"}, pairs{"relabelled_pairs"}, joins{"diamonds"};
    for (unsigned k = 1; k <= 4; ++k)
        for (unsigned i = 0; i < 32; ++i) generous.check(random_generous(i, k), (k-1)*32+i);
    for (unsigned i = 0; i < 64; ++i) {
        auto p = tight(i);
        verify(p.first, p.second, "prior witness");
        previous.check(p.first, i);
    }
    for (unsigned i = 1000; i < 1064; ++i) {
        auto p = relabel(tight(i), i);
        verify(p.first, p.second, "fresh pair witness");
        pairs.check(p.first, i);
    }
    for (unsigned i = 2000; i < 2064; ++i) {
        auto p = diamonds(i);
        verify(p.first, p.second, "fresh diamond witness");
        joins.check(p.first, i);
    }
    for (auto* group : {&generous, &previous, &pairs, &joins}) group->print();
    require(generous.baseline == 128 && previous.baseline == 55, "frozen baseline drift");
    require(previous.resilient == previous.samples && pairs.resilient == pairs.samples &&
            joins.resilient == joins.samples, "frozen fixture recovery regressed");
}
} // namespace

int main() {
    try {
        controls();
        matrix();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
