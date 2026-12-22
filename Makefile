CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
.PHONY: all test clean
all: build/dag-schedule build/dag-tensor
build/dag-schedule: src/main.cpp src/scheduler.cpp include/dag/scheduler.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/main.cpp src/scheduler.cpp -o $@
build/test: tests/test.cpp src/scheduler.cpp include/dag/scheduler.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/test.cpp src/scheduler.cpp -o $@
build/validation: tests/validation.cpp src/scheduler.cpp include/dag/scheduler.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/validation.cpp src/scheduler.cpp -o $@
build/online-test: tests/online_test.cpp src/online.cpp src/scheduler.cpp include/dag/online.hpp include/dag/scheduler.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/online_test.cpp src/online.cpp src/scheduler.cpp -o $@
build/dag-tensor: src/tensor_main.cpp src/tensor.cpp src/tensor_resilient.cpp include/dag/tensor.hpp include/dag/tensor_resilient.hpp include/dag/scheduler.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) src/tensor_main.cpp src/tensor.cpp src/tensor_resilient.cpp src/scheduler.cpp -o $@
build/tensor-test: tests/tensor_test.cpp src/tensor.cpp include/dag/tensor.hpp include/dag/scheduler.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/tensor_test.cpp src/tensor.cpp src/scheduler.cpp -o $@
build/resilient-test: tests/resilient_test.cpp src/tensor.cpp src/tensor_resilient.cpp include/dag/tensor_resilient.hpp
	mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests/resilient_test.cpp src/tensor.cpp src/tensor_resilient.cpp src/scheduler.cpp -o $@
test: build/test build/validation build/online-test build/tensor-test build/resilient-test build/dag-tensor
	./build/test
	./build/validation
	./build/online-test
	./build/tensor-test
	./build/resilient-test
	./build/dag-tensor < examples/tensor_transfer.txt
	./build/dag-tensor < examples/tensor_local.txt
	./build/dag-tensor resilient < examples/tensor_stall.txt
clean:
	rm -rf build
