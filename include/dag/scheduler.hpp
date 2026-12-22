#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>
namespace dag {
using Tick = std::int64_t;
struct Task { Tick duration, memory, release; std::vector<std::size_t> predecessors; };
struct Device { Tick memory; std::size_t slots; };
struct Placement { std::size_t device; Tick start, end; };
enum class Policy { fifo, critical_path };
struct Schedule { std::vector<Placement> tasks; Tick makespan = 0; };
Schedule schedule(const std::vector<Task>&, const std::vector<Device>&, Policy = Policy::critical_path);
std::string validate(const std::vector<Task>&, const std::vector<Device>&, const Schedule&);
}
