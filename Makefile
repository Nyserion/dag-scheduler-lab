CXX ?= c++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -Iinclude
.PHONY: all test clean
all: build/dag-schedule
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
test: build/test build/validation build/online-test
	./build/test
	./build/validation
	./build/online-test
clean:
	rm -rf build
