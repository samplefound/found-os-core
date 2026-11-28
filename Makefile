# SPDX-License-Identifier: MIT
# The core's own tests (tests/core_tests.cpp) against the core's sources that
# need no JUCE, on Linux: `make test`, from tests/test_core.py or a product's
# build (./build.sh in melodee-sample and melodee-move run it in their build
# images). Products build the core through core.mk, never through this file.
CORE := .
include core.mk
CXX ?= g++
CXXFLAGS := -std=c++17 -O2 -pthread -Wall -Wextra -Werror -MMD -MP
JUCE_SOURCES := $(shell grep -l juce $(CORE_SOURCES))
TEST_SOURCES := $(filter-out $(JUCE_SOURCES),$(CORE_SOURCES)) tests/core_tests.cpp
TEST_OBJECTS := $(patsubst %.cpp,build/obj/%.o,$(TEST_SOURCES))

# Found OS 0.8.1 (Worn PK): every effect at its extremes, the runaway guard and the master's ceiling
# (tests/runaway_tests.cpp), a binary of its own so it runs on its threads beside the rest.
RUNAWAY_OBJECTS := $(patsubst %.cpp,build/obj/%.o,$(filter-out $(JUCE_SOURCES),$(CORE_SOURCES)) tests/runaway_tests.cpp)

.PHONY: test
test: build/core-tests build/runaway-tests
	build/core-tests
	build/runaway-tests
build/core-tests: $(TEST_OBJECTS)
	$(CXX) $(CXXFLAGS) $^ -o $@
build/runaway-tests: $(RUNAWAY_OBJECTS)
	$(CXX) $(CXXFLAGS) $^ -o $@
build/obj/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CORE_CPPFLAGS) $(CXXFLAGS) -c $< -o $@
-include $(TEST_OBJECTS:.o=.d) build/obj/tests/runaway_tests.d
