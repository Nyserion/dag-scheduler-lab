#include "dag/tensor_resilient.hpp"
#include <iostream>
#include <stdexcept>
#include <string>

int main(int argc, char** argv) {
    try {
        bool resilient = false;
        if (argc == 2 && std::string(argv[1]) == "resilient") resilient = true;
        else if (argc != 1 && (argc != 2 || std::string(argv[1]) != "greedy"))
            throw std::invalid_argument("usage: dag-tensor [greedy|resilient] < input.txt");
        dag::Tick n, d, bandwidth;
        if (!(std::cin >> n >> d >> bandwidth) || n < 0 || n > 100000 ||
            d <= 0 || d > 10000 || bandwidth <= 0)
            throw std::invalid_argument("invalid task/device count or bandwidth");
        std::vector<dag::Device> devices(static_cast<std::size_t>(d));
        for (auto& device : devices) {
            dag::Tick slots;
            if (!(std::cin >> device.memory >> slots) || device.memory < 0 ||
                slots <= 0 || slots > 100000)
                throw std::invalid_argument("invalid device");
            device.slots = static_cast<std::size_t>(slots);
        }
        std::vector<dag::TensorTask> tasks(static_cast<std::size_t>(n));
        for (auto& task : tasks) {
            dag::Tick device, inputs;
            if (!(std::cin >> task.duration >> task.workspace >> task.release >> device >> inputs) ||
                device < 0 || device >= d || inputs < 0 || inputs > n)
                throw std::invalid_argument("invalid task");
            task.device = static_cast<std::size_t>(device);
            task.inputs.resize(static_cast<std::size_t>(inputs));
            for (auto& input : task.inputs) {
                dag::Tick p;
                if (!(std::cin >> p >> input.bytes) || p < 0 || p >= n)
                    throw std::invalid_argument("invalid dependency");
                input.producer = static_cast<std::size_t>(p);
            }
        }
        std::string trailing;
        if (std::cin >> trailing) throw std::invalid_argument("unexpected trailing input");
        const auto result = resilient ? dag::schedule_tensors_resilient(tasks, devices, bandwidth)
                                      : dag::schedule_tensors(tasks, devices, bandwidth);
        std::cout << "kind,task,producer,source,destination,start,end,bytes\n";
        for (std::size_t i = 0; i < result.tasks.size(); ++i) {
            const auto& p = result.tasks[i];
            std::cout << "compute," << i << ",," << p.device << ',' << p.device << ','
                      << p.start << ',' << p.end << ",\n";
        }
        for (const auto& t : result.transfers) {
            dag::Tick bytes = 0;
            for (auto input : tasks[t.consumer].inputs)
                if (input.producer == t.producer) bytes = input.bytes;
            std::cout << "transfer," << t.consumer << ',' << t.producer << ',' << t.source
                      << ',' << t.destination << ',' << t.start << ',' << t.end << ',' << bytes << '\n';
        }
        std::cerr << "makespan=" << result.makespan << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
