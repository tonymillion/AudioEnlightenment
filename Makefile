CXX      ?= clang++
STD      ?= -std=c++11
OPT      ?= -O2
WARN     ?= -Wall -Wextra -Wpedantic
INCLUDES := -Isrc
MINIAUDIO_HDR := third_party/miniaudio/miniaudio.h
MINIAUDIO_INC := -isystem third_party/miniaudio

# Toggle vectorization: make SIMD=1 (default) or make SIMD=0
SIMD       ?= 1
# Print vectorization remarks: make VEC_REPORT=1 (or run `make vec-report`)
VEC_REPORT ?= 0

UNAME_S := $(shell uname -s)
UNAME_M := $(shell uname -m)
IS_GCC  := $(findstring g++,$(notdir $(CXX)))

ifeq ($(SIMD),1)
	SIMD_FLAGS := -DAE_ENABLE_SIMD=1
	ifneq ($(IS_GCC),)
		SIMD_FLAGS += -ftree-vectorize
	else
		SIMD_FLAGS += -fvectorize -fslp-vectorize
	endif
	ifeq ($(UNAME_M),x86_64)
		SIMD_FLAGS += -march=native
	else ifeq ($(UNAME_M),arm64)
		SIMD_FLAGS += -mcpu=native
	else ifeq ($(UNAME_M),aarch64)
		SIMD_FLAGS += -mcpu=native
	endif
else
	SIMD_FLAGS := -DAE_ENABLE_SIMD=0
	ifneq ($(IS_GCC),)
		SIMD_FLAGS += -fno-tree-vectorize
	else
		SIMD_FLAGS += -fno-vectorize -fno-slp-vectorize
	endif
endif

ifeq ($(VEC_REPORT),1)
	ifneq ($(IS_GCC),)
		VEC_FLAGS := -fopt-info-vec-optimized -fopt-info-vec-missed
	else
		VEC_FLAGS := -Rpass=loop-vectorize -Rpass-missed=loop-vectorize -Rpass-analysis=loop-vectorize
	endif
else
	VEC_FLAGS :=
endif

# Keep $(SIMD_FLAGS) after $(OPT) so -O2/-O3 cannot re-enable vectorization when SIMD=0
CXXFLAGS ?= $(STD) $(OPT) $(WARN) $(INCLUDES) $(SIMD_FLAGS) $(VEC_FLAGS)
LDFLAGS  ?= -lm

# Platform audio/threading flags for miniaudio (mp3play / mp3reverse)
AUDIO_LDFLAGS := -lpthread
ifeq ($(UNAME_S),Linux)
	AUDIO_LDFLAGS += -ldl
endif

BUILD_DIR    := build
LIB_NAME     := $(BUILD_DIR)/libaudioenlightenment.a
CONFIG_ID    := simd$(SIMD)_opt$(subst -,,$(OPT))_vec$(VEC_REPORT)
CONFIG_STAMP := $(BUILD_DIR)/.cfg_$(CONFIG_ID)

CORE_SRCS := \
	src/bitstream.cpp \
	src/crc16.cpp \
	src/header.cpp \
	src/huffman.cpp \
	src/layer1decoder.cpp \
	src/layer2decoder.cpp \
	src/layer3decoder.cpp \
	src/layer3decoderv2.cpp \
	src/maindatabuffer.cpp \
	src/mpegaudioframeextractor.cpp \
	src/mpegaudioframeextractorv2.cpp \
	src/sideinfo.cpp \
	src/synthesisfilter.cpp \
	src/synthesisfilterv2.cpp \
	src/synthesisfilterSIMD.cpp \
	src/synthesistables.cpp \
	src/xingheader.cpp

CORE_OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/%.o,$(CORE_SRCS))
CORE_DEPS := $(CORE_OBJS:.o=.d)

TOOLS := $(BUILD_DIR)/mp3decode $(BUILD_DIR)/mp3play $(BUILD_DIR)/mp3reverse $(BUILD_DIR)/checkpeaks $(BUILD_DIR)/aexingfix

.DEFAULT_GOAL := help
.PHONY: help all lib tools mp3decode mp3play mp3reverse checkpeaks aexingfix check vec-report test clean

help:
	@echo "AudioEnlightenment Build Targets:"
	@echo "  make help        Show this help message (default)"
	@echo "  make all         Build static library and all CLI tools"
	@echo "  make lib         Build static library ($(LIB_NAME))"
	@echo "  make tools       Build all CLI tools ($(TOOLS))"
	@echo "  make mp3decode   Build WAV decoder CLI ($(BUILD_DIR)/mp3decode)"
	@echo "  make mp3play     Build miniaudio player CLI ($(BUILD_DIR)/mp3play)"
	@echo "  make mp3reverse  Build reverse player CLI ($(BUILD_DIR)/mp3reverse)"
	@echo "  make checkpeaks  Build peak/RMS checker CLI ($(BUILD_DIR)/checkpeaks)"
	@echo "  make aexingfix   Build Xing/Info header fixer CLI ($(BUILD_DIR)/aexingfix)"
	@echo "  make check       Run syntax-only check on core sources"
	@echo "  make vec-report  Force rebuild with compiler vectorization remarks"
	@echo "  make test        Build and run test suite (when tests/*.cpp exist)"
	@echo "  make clean       Remove $(BUILD_DIR)/"
	@echo ""
	@echo "Build Options:"
	@echo "  SIMD=1|0         Enable/disable vectorization (current: SIMD=$(SIMD))"
	@echo "  OPT=-O2|-O3|-Og  Optimization level (current: OPT=$(OPT))"
	@echo "  VEC_REPORT=1|0   Print vectorized/missed loops (current: VEC_REPORT=$(VEC_REPORT))"
	@echo "  CXX=clang++|g++  C++ compiler (current: CXX=$(CXX))"
	@echo ""
	@echo "Examples:"
	@echo "  make all"
	@echo "  make all SIMD=0"
	@echo "  make vec-report"
	@echo "  make mp3play OPT=-O3"
	@echo "  make mp3reverse"
	@echo "  make checkpeaks"
	@echo "  make aexingfix"

all: lib tools

lib: $(LIB_NAME)

tools: $(TOOLS)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

# Rebuilds objects automatically if SIMD, OPT, or VEC_REPORT changes
$(CONFIG_STAMP): | $(BUILD_DIR)
	@rm -f $(BUILD_DIR)/.cfg_*
	@touch $@

$(BUILD_DIR)/%.o: src/%.cpp $(CONFIG_STAMP)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@

$(LIB_NAME): $(CORE_OBJS)
	ar rcs $@ $^

mp3decode: $(BUILD_DIR)/mp3decode

$(BUILD_DIR)/mp3decode: $(LIB_NAME) tools/mp3decode/mp3decode.cpp
	$(CXX) $(CXXFLAGS) tools/mp3decode/mp3decode.cpp $(LIB_NAME) $(LDFLAGS) -o $@

mp3play: $(BUILD_DIR)/mp3play

$(BUILD_DIR)/mp3play: $(LIB_NAME) tools/mp3play/mp3play.cpp $(MINIAUDIO_HDR)
	$(CXX) $(CXXFLAGS) $(MINIAUDIO_INC) tools/mp3play/mp3play.cpp $(LIB_NAME) $(LDFLAGS) $(AUDIO_LDFLAGS) -o $@

mp3reverse: $(BUILD_DIR)/mp3reverse

$(BUILD_DIR)/mp3reverse: $(LIB_NAME) tools/mp3reverse/mp3reverse.cpp $(MINIAUDIO_HDR)
	$(CXX) $(CXXFLAGS) $(MINIAUDIO_INC) tools/mp3reverse/mp3reverse.cpp $(LIB_NAME) $(LDFLAGS) $(AUDIO_LDFLAGS) -o $@

checkpeaks: $(BUILD_DIR)/checkpeaks

$(BUILD_DIR)/checkpeaks: $(LIB_NAME) tools/checkpeaks.cpp
	$(CXX) $(CXXFLAGS) tools/checkpeaks.cpp $(LIB_NAME) $(LDFLAGS) -o $@

aexingfix: $(BUILD_DIR)/aexingfix

$(BUILD_DIR)/aexingfix: $(LIB_NAME) tools/aexingfix/aexingfix.cpp
	$(CXX) $(CXXFLAGS) tools/aexingfix/aexingfix.cpp $(LIB_NAME) $(LDFLAGS) -o $@

check:
	$(CXX) $(STD) $(WARN) $(INCLUDES) $(SIMD_FLAGS) -fsyntax-only $(CORE_SRCS)

vec-report:
	@$(MAKE) clean
	@$(MAKE) lib SIMD=1 VEC_REPORT=1

test: $(LIB_NAME)
	@if [ -d tests ] && ls tests/*.cpp >/dev/null 2>&1; then \
		$(CXX) $(CXXFLAGS) tests/*.cpp $(LIB_NAME) $(LDFLAGS) -o $(BUILD_DIR)/run_tests && $(BUILD_DIR)/run_tests; \
	else \
		echo "No tests/*.cpp files yet."; \
	fi

clean:
	rm -rf $(BUILD_DIR)

-include $(CORE_DEPS)
