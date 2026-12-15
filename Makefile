CXX      ?= clang++
CXXFLAGS ?= -std=c++11 -O2 -Wall -Wextra -Wpedantic -Isrc
LDFLAGS  ?= -lm

BUILD_DIR := build
LIB_NAME  := $(BUILD_DIR)/libaudioenlightenment.a

CORE_SRCS := \
	src/bitstream.cpp \
	src/header.cpp \
	src/huffman.cpp \
	src/layer3decoder.cpp \
	src/maindatabuffer.cpp \
	src/mpegaudioframeextractor.cpp \
	src/sideinfo.cpp \
	src/synthesisfilter.cpp \
	src/synthesisfilterv2.cpp \
	src/synthesisfilterSIMD.cpp \
	src/synthesistables.cpp \
	src/xingheader.cpp

CORE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))
CORE_DEPS := $(CORE_OBJS:.o=.d)

.PHONY: all lib check mp3decode test clean

all: lib

lib: $(LIB_NAME)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: src/%.cpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(LIB_NAME): $(CORE_OBJS)
	ar rcs $@ $^

check:
	$(CXX) -std=c++11 -Wall -Wextra -Wpedantic -Isrc -fsyntax-only $(CORE_SRCS)

mp3decode: $(LIB_NAME) tools/mp3decode/main.cpp
	$(CXX) $(CXXFLAGS) tools/mp3decode/main.cpp $(LIB_NAME) $(LDFLAGS) -o $(BUILD_DIR)/mp3decode

test: $(LIB_NAME)
	@if [ -d tests ] && ls tests/*.cpp >/dev/null 2>&1; then \
		$(CXX) $(CXXFLAGS) tests/*.cpp $(LIB_NAME) $(LDFLAGS) -o $(BUILD_DIR)/run_tests && $(BUILD_DIR)/run_tests; \
	else \
		echo "No tests/*.cpp files yet."; \
	fi

clean:
	rm -rf $(BUILD_DIR)

-include $(CORE_DEPS)
