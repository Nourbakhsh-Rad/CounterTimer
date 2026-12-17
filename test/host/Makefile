# Host-side unit tests. Run with:  make -C test/host
CXX      ?= g++
CXXFLAGS ?= -std=c++11 -Wall -Wextra -pedantic -g
SAN      ?= -fsanitize=address,undefined
SRC       = ../../src
LIBSRC    = $(SRC)/CounterTimer.cpp $(SRC)/CounterTimerPlatform.cpp
BUILD     = build

.PHONY: all test clean
all: test

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/test_core: test_core.cpp $(LIBSRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(SAN) -I$(SRC) test_core.cpp $(LIBSRC) -o $@

$(BUILD)/test_arduino_clock: test_arduino_clock.cpp $(LIBSRC) | $(BUILD)
	$(CXX) $(CXXFLAGS) $(SAN) -DARDUINO=10819 -Imock -I$(SRC) test_arduino_clock.cpp $(LIBSRC) -o $@

test: $(BUILD)/test_core $(BUILD)/test_arduino_clock
	./$(BUILD)/test_core
	./$(BUILD)/test_arduino_clock

clean:
	rm -rf $(BUILD)
