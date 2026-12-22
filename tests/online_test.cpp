#include "dag/online.hpp"

#include <algorithm>
#include <iostream>
#include <limits>
#include <random>
#include <stdexcept>

using namespace dag;

static void expect(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

static bool equal(Placement a, Placement b) {
    return a.start == b.start && a.end == b.end && a.device == b.device;
}

template<class Error, class F>
static void rejects(F&& f) {
    try { f(); } catch (const Error&) { return; }
    throw std::runtime_error("expected exception");
}

static void prefix_and_order() {
    const std::vector<Device> devices{{8, 1}, {4, 1}};
    OnlineScheduler a(devices), b(devices);
    const std::vector<Arrival> prefix{{7, 2, {}}, {3, 8, {}}, {1, 8, {1}}};
    a.admit(0, prefix);
    b.admit(0, prefix);
    expect(equal(a.placement(0).value(), Placement{1, 0, 7}), "best fit");
    expect(!a.placement(2), "blocked child published early");
    a.admit(3, {{9, 8, {1}}, {1, 1, {5}}, {1, 2, {0}}});
    b.admit(3, {});
    for (auto id : {0u, 1u, 2u})
        expect(equal(a.placement(id).value(), b.placement(id).value()), "arrival changed prefix");
    expect(equal(a.placement(2).value(), Placement{0, 3, 4}), "equal-time completion");
    a.admit(8, {{2, 4, {0, 1}}});
    auto result = a.finish();
    expect(equal(result.tasks[4], Placement{1, 8, 9}), "forward reference");
    expect(equal(result.tasks[6], Placement{1, 9, 11}), "completed predecessors");
    auto again = a.finish();
    expect(again.makespan == result.makespan, "finish not idempotent");
    rejects<std::logic_error>([&] { a.admit(20, {}); });
}

static void failures() {
    rejects<std::invalid_argument>([] { OnlineScheduler s({}); });
    rejects<std::invalid_argument>([] { OnlineScheduler s({{1, 0}}); });
    rejects<std::invalid_argument>([] { OnlineScheduler s({{-1, 2}}); });
    OnlineScheduler s({{5, 1}});
    s.admit(1, {{2, 5, {}}, {1, 2, {0}}});
    const std::vector<std::vector<Arrival>> invalid{
        {{0, 0, {}}}, {{-1, 0, {}}}, {{1, -1, {}}}, {{1, 6, {}}},
        {{1, 0, {3}}}, {{1, 0, {0, 0}}}, {{1, 0, {2}}},
        {{1, 0, {3}}, {1, 0, {2}}},
        {{std::numeric_limits<Tick>::max(), 0, {}}}
    };
    for (const auto& batch : invalid) {
        rejects<std::invalid_argument>([&] { s.admit(50, batch); });
        expect(s.now() == 1 && s.size() == 2 && !s.placement(1), "invalid batch mutated state");
    }
    rejects<std::invalid_argument>([&] { s.admit(0, {}); });
    rejects<std::out_of_range>([&] { (void)s.placement(2); });
    s.admit(3, {});
    expect(equal(s.placement(1).value(), Placement{0, 3, 4}), "advance lost event");
    OnlineScheduler empty({{0, 1}});
    empty.admit(1000000000000LL, {});
    expect(empty.finish().makespan == 0, "idle clock counted in makespan");
    OnlineScheduler serial({{0, 1}});
    serial.admit(0, {{2, 0, {}}});
    serial.admit(0, {{1, 0, {}}});
    expect(!serial.placement(1) && serial.finish().tasks[1].start == 2, "same-time ordered calls");
}

// The whole-input FIFO scheduler is a differential oracle on this domain.
// Independent interval/dependency validation also checks every result.
static void differential() {
    for (unsigned seed = 0; seed < 192; ++seed) {
        std::mt19937 rng(seed);
        const auto device_count = 1 + rng() % 4;
        std::vector<Device> devices;
        Tick max_memory = 0;
        for (unsigned i = 0; i < device_count; ++i) {
            const Tick mem = 1 + rng() % 16;
            max_memory = std::max(max_memory, mem);
            devices.push_back({mem, 1 + rng() % 3});
        }
        OnlineScheduler online(devices);
        std::vector<Task> tasks;
        Tick t = rng() % 5;
        for (int k = 0; k < 8; ++k) {
            const std::size_t base = tasks.size(), n = 1 + rng() % 9;
            std::vector<Arrival> batch;
            for (std::size_t i = 0; i < n; ++i) {
                std::vector<std::size_t> parents;
                for (std::size_t p = 0; p < base + n; ++p) {
                    // Local IDs in descending topological order, to exercise
                    // forward references from each batch to nodes in it.
                    if ((p < base || p > base + i) && rng() % 12 == 0) parents.push_back(p);
                }
                const Tick duration = 1 + rng() % 13;
                const Tick memory = rng() % (max_memory + 1);
                batch.push_back({duration, memory, parents});
                tasks.push_back({duration, memory, t, parents});
            }
            online.admit(t, batch);
            t += 1 + rng() % 12;
        }
        auto actual = online.finish();
        expect(validate(tasks, devices, actual).empty(), "invalid generated schedule");
        auto reference = schedule(tasks, devices, Policy::fifo);
        expect(actual.makespan == reference.makespan, "FIFO makespan differs");
        for (std::size_t i = 0; i < tasks.size(); ++i)
            expect(equal(actual.tasks[i], reference.tasks[i]), "FIFO task placement differs");
    }
}

int main() {
    prefix_and_order();
    failures();
    differential();
    std::cout << "online: edge cases and 192 FIFO differential seeds passed\n";
}
