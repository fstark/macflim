# Set default parallel build option (sub-makes share the jobs of the first one)
ifeq ($(MAKELEVEL),0)
    MAKEFLAGS += -j16
endif

# The following two lines were for compilation under homebrew on Mac M1
# They may or may not be still necessary
# -Wsign-compare -Wchar-subscripts -Wunused-but-set-variable -Wunused-variable 

# Compiler needs to support C++20
CPP = g++-14

# Extract version: VERSION file first (one dir up), then git describe, then fallback
VERSION ?= $(shell cat ../VERSION 2>/dev/null || git describe --tags --always --dirty 2>/dev/null || echo "dev-unknown")

# Detect operating system and architecture
UNAME_S := $(shell uname -s)
UNAME_M := $(shell uname -m)

# Platform-specific settings
ifeq ($(UNAME_S),Darwin)
    # macOS with Homebrew
    BREW_PREFIX := $(shell brew --prefix 2>/dev/null || echo /usr/local)
    CXXFLAGS += -I$(BREW_PREFIX)/include/
    LDLIBS += -L$(BREW_PREFIX)/lib/ -Wl,-rpath,@executable_path/lib
else ifneq ($(OS),Windows_NT)
    # Linux or other Unix
    CXXFLAGS += -I/opt/homebrew/include/
endif

# Any Windows shell: MinGW, MSYS2, clang
ifeq ($(OS),Windows_NT)
    EXE := .exe
    SOCKET_LIBS := -lws2_32
endif

TARGET := ../flimmaker$(EXE)
FFMPEG_LIBS := -lavformat -lavcodec -lswscale -lswresample -lavutil

# Kind of build: release, debug or coverage. Each has its own objects, in build/<kind>/,
# so that one never reuses what another compiled with different flags.
BUILD = release
OBJDIR := build/$(BUILD)

FLAGS_release := -O3
FLAGS_debug := -O0 -g
FLAGS_coverage := -O0 --coverage

# GCC has no ubsan library on Apple Silicon
ifneq ($(UNAME_S)-$(UNAME_M),Darwin-arm64)
    FLAGS_debug += -fsanitize=undefined
endif

ifndef FLAGS_$(BUILD)
    $(error Unknown BUILD '$(BUILD)': use release, debug or coverage)
endif

# -ffp-contract=off: without it, the optimiser merges multiplications and additions on some
# processors, which changes the rounding in the dithering, so the flims
CXXFLAGS += -Wall -Werror -Wno-deprecated-declarations -Wextra -std=c++2a -ffp-contract=off -I. -DVERSION=\"$(VERSION)\" $(FLAGS_$(BUILD))

# Copies a program from build/ to where it is used. Removes the old one first: macOS can kill
# a program whose file was overwritten in place.
define install_program
@cmp -s $< $@ || { echo "$< -> $@"; rm -f $@; cp $< $@; }
endef

# Default compile target
all: release

.PHONY: all debug release tools test test-reference clean coverage coverage-clean format flimplayer flimstreamer FORCE

release: $(TARGET)

debug:
	$(MAKE) BUILD=debug $(TARGET)

# The programs outside build/ can come from any kind of build: always compare them
$(TARGET): $(OBJDIR)/flimmaker$(EXE) FORCE
	$(install_program)

unit_tests: $(OBJDIR)/unit_tests$(EXE) FORCE
	$(install_program)

FORCE:

# Work in progress, not part of releases (need SDL2 and POSIX sockets)
tools: flimplayer flimstreamer

test: release unit_tests
	./unit_tests
	cd ../tests && bash run_tests.sh

test-reference: release
	cd ../tests && bash run_tests.sh --make-reference

# List of object files
OBJS = $(addprefix $(OBJDIR)/, grayscale.o writer.o ruler.o watermark.o filesystem_reader.o ffmpeg_reader.o flimmaker.o common.o flim.o subtitles.o flimutil.o dithering_parameters.o pass_encoder.o encode_images.o encode_frame.o decoder.o flim_reader.o profile.o flimencoder.o poster.o cmdline.o seek.o tags.o)

# Include the dependency files
-include $(OBJS:.o=.d)

$(OBJDIR)/flimmaker$(EXE): $(OBJS)
	${CPP} ${CXXFLAGS} $(LDLIBS) $(OBJS) $(FFMPEG_LIBS) -o $@

# Unit test files
TEST_OBJS = $(addprefix $(OBJDIR)/, test/test_main.o test/test_common.o test/test_imgcompress.o test/test_bitmap.o test/test_codecs.o \
            test/test_encoding_result.o test/test_frame.o test/test_profile.o test/test_ditherer.o \
            test/test_binary_io.o test/test_ruler.o test/test_string_utils.o test/test_timing.o test/test_arg_iterator.o \
            test/test_packzmap.o test/test_flim_file.o test/test_flim_errors.o test/test_grayscale_conversions.o test/test_grayscale_filters.o \
            test/test_dithering_parameters.o test/test_watermark.o test/test_subtitles.o test/test_grayscale_io.o \
            test/test_cmdline.o test/test_pass_encoder.o test/test_encode_images.o test/test_flimencoder.o \
            test/test_filesystem_reader.o test/test_audio_sample.o test/test_encode_frame.o test/test_decoder.o test/test_client_state_tracker.o test/test_streaming_loop.o test/test_adaptive_rate_controller.o test/test_protocol.o test/test_streaming_session.o test/test_udp_transport.o test/test_catalogue.o test/test_poster.o test/test_tags.o test/test_credits.o test/test_television.o test/test_stubs.o test/test_seek.o test/test_mac_codec.o mac/Codec.o)
TEST_SHARED_OBJS = $(addprefix $(OBJDIR)/, poster.o common.o ruler.o profile.o grayscale.o \
                   dithering_parameters.o watermark.o flim.o subtitles.o \
                   cmdline.o pass_encoder.o encode_images.o encode_frame.o decoder.o flim_reader.o streaming/client_state_tracker.o streaming/adaptive_rate_controller.o streaming/protocol.o streaming/streaming_session.o streaming/flim_source.o streaming/credits.o streaming/television.o streaming/credits_font.o streaming/catalogue.o streaming/client_reserve.o streaming/udp_transport.o flimutil.o \
                   ffmpeg_reader.o filesystem_reader.o flimencoder.o writer.o seek.o tags.o)

-include $(TEST_OBJS:.o=.d) $(TEST_SHARED_OBJS:.o=.d)

$(OBJDIR)/unit_tests$(EXE): $(TEST_OBJS) $(TEST_SHARED_OBJS)
	${CPP} ${CXXFLAGS} $(LDLIBS) $(TEST_OBJS) $(TEST_SHARED_OBJS) $(FFMPEG_LIBS) $(SOCKET_LIBS) -o $@

# The decoders of the Mac player, to test them here. THINK C has 16 bits int and 32 bits long:
# int becomes short, then long becomes int. The assembly is removed.
MAC_TYPES = sed -E -e '/^[[:space:]]*asm$$/,/^[[:space:]]}$$/d' \
            -e 's/(^|[^A-Za-z0-9_])int([^A-Za-z0-9_]|$$)/\1short\2/g' \
            -e 's/(^|[^A-Za-z0-9_])long([^A-Za-z0-9_]|$$)/\1int\2/g'

$(OBJDIR)/mac/%: ../macsrc/%
	@mkdir -p $(@D)
	$(MAC_TYPES) $< > $@

$(OBJDIR)/mac/Codec.o: $(OBJDIR)/mac/Codec.c $(OBJDIR)/mac/Codec.h test/mac/Util.h
	${CPP} -x c -std=gnu89 -w -fno-strict-aliasing $(FLAGS_$(BUILD)) -Itest/mac -include Util.h -c $< -o $@

$(OBJDIR)/test/test_mac_codec.o: CXXFLAGS += -Itest/mac -I$(OBJDIR)/mac
$(OBJDIR)/test/test_mac_codec.o: $(OBJDIR)/mac/Codec.h

# --- flimplayer (SDL2-based .flim player and streaming client) ---

SDL2_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL2_LIBS := $(shell pkg-config --libs sdl2 2>/dev/null)

PLAYER_TARGET := ../flimplayer
PLAYER_OBJS = $(addprefix $(OBJDIR)/, flimplayer.o tags.o common.o flim.o decoder.o flim_reader.o grayscale.o \
              streaming/protocol.o streaming/client_reserve.o streaming/udp_client.o)

-include $(PLAYER_OBJS:.o=.d)

$(OBJDIR)/flimplayer.o: CXXFLAGS += $(SDL2_CFLAGS)

flimplayer: $(PLAYER_OBJS)
	${CPP} ${CXXFLAGS} $(LDLIBS) $(PLAYER_OBJS) $(SDL2_LIBS) $(SOCKET_LIBS) -o $(PLAYER_TARGET)

# --- flimstreamer (UDP streaming server for .flim files) ---

STREAMER_TARGET := ../flimstreamer
STREAMER_OBJS = $(addprefix $(OBJDIR)/, flimstreamer.o tags.o common.o flim.o decoder.o flim_reader.o grayscale.o \
                encode_frame.o dithering_parameters.o ruler.o watermark.o subtitles.o profile.o \
                streaming/client_state_tracker.o streaming/adaptive_rate_controller.o streaming/protocol.o \
                streaming/streaming_session.o streaming/flim_source.o streaming/catalogue.o streaming/credits.o streaming/television.o streaming/credits_font.o \
                streaming/udp_transport.o)

-include $(STREAMER_OBJS:.o=.d)

flimstreamer: $(STREAMER_OBJS)
	${CPP} ${CXXFLAGS} $(LDLIBS) $(STREAMER_OBJS) $(SOCKET_LIBS) -o $(STREAMER_TARGET)

# Coverage analysis
# Usage: make coverage
# Rebuilds tests with coverage instrumentation, runs them, and generates HTML report
coverage:
	@rm -f coverage*.html coverage*.css
	@if [ -d build/coverage ]; then find build/coverage -name '*.gcda' -delete; fi
	$(MAKE) BUILD=coverage build/coverage/unit_tests$(EXE)
	build/coverage/unit_tests$(EXE)
	gcovr --gcov-executable gcov-14 --gcov-ignore-parse-errors=suspicious_hits.warn_once_per_file --root . --filter='.*\.(cpp|hpp)$$' --exclude='test/' --html-details coverage.html --print-summary
	@echo ""
	@echo "Coverage report generated: coverage.html"

coverage-clean:
	rm -rf build/coverage
	rm -f coverage*.html coverage*.css

# The second line removes what older versions of this Makefile left next to the sources
clean: coverage-clean
	rm -rf build
	rm -f *.o *.d test/*.o test/*.d streaming/*.o streaming/*.d *.gc?? test/*.gc?? streaming/*.gc??
	rm -f ../flimmaker ../flimmaker.exe ../flimplayer ../flimstreamer unit_tests unit_tests.exe

format:
	clang-format -i *.cpp *.hpp test/*.cpp streaming/*.cpp streaming/*.hpp

# All objects, including those of test/ and streaming/
$(OBJDIR)/%.o: %.cpp
	@mkdir -p $(@D)
	${CPP} $(CXXFLAGS) -MMD -MP -c $< -o $@
