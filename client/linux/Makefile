CXX ?= c++
CPPFLAGS += -isystem ../../third_party
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++17 -Wall -Wextra -Werror -pthread
HEADERS = ../../third_party/httplib.h ../../third_party/json.hpp ../../third_party/keccak256.hpp

.PHONY: all test
all: build/godbrain-memory

build:
	mkdir -p build

build/godbrain-memory: main.cpp $(HEADERS) | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) main.cpp -o $@

build/client-tests: tests.cpp main.cpp $(HEADERS) | build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) tests.cpp -o $@

test: build/client-tests
	./build/client-tests
