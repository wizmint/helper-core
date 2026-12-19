# helper-core. The core and its tests need a C11 compiler and make; nothing else.
#
#   make            the library (build/libhelpercore.a) and the terminal shell (build/helper)
#   make test       the tests in tests/cases through the core, and tests/shell through the chat on a fake model
#   make check      the symbol check: the core links against nothing that reaches the outside world
#   make sanitize   the tests again under AddressSanitizer and UndefinedBehaviorSanitizer
#   make fuzz       the fuzzer (clang with libFuzzer, as on Linux; on a Mac, LLVM's own clang: CC=.../bin/clang)
#   make fuzz-run   build it and run it for FUZZ_TIME seconds (600), from the test sessions and the dictionary;
#                   what it finds is kept in build-fuzz/corpus, so the next run goes on from there
#   make shell-test the terminal shell's chat mode with a scripted fake model (build/helper-fake): tests/shell
#   make chat       the terminal shell with a real model (build-chat/helper): needs CMake and a C++17 compiler, and
#                   builds llama.cpp from vendor/llama.cpp (git submodule update --init) the first time

CC ?= cc
BUILD ?= build
CFLAGS ?= -O2 -g
SAN ?=
EXE :=
PLATFORM := posix
ifeq ($(OS),Windows_NT)
EXE := .exe
PLATFORM := windows
endif

YYJSON_FLAGS := -DYYJSON_DISABLE_FILE=1 -DYYJSON_DISABLE_INCR_READER=1 -DYYJSON_DISABLE_UTILS=1 \
                -DYYJSON_DISABLE_NON_STANDARD=1
CPPFLAGS += -Iinclude -Isrc -Ivendor/yyjson $(YYJSON_FLAGS)
WARN := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Werror

PURE := arena plan registry compact update
BOUNDARY := codec abi
CORE_OBJS := $(addprefix $(BUILD)/,$(addsuffix .o,$(PURE) $(BOUNDARY))) $(BUILD)/yyjson.o
LIB := $(BUILD)/libhelpercore.a
BIN := $(BUILD)/helper$(EXE)
# The chat mode as it is, on a fake model (shell/fake_model.c) instead of llama.cpp: fast, and no model needed.
FAKE := $(BUILD)/helper-fake$(EXE)
SHELL_SRC := shell/cli.c shell/chat_mode.c shell/commands.c shell/messages.c shell/screen.c shell/settings.c shell/markup.c shell/tools.c shell/fake_model.c shell/platform_$(PLATFORM).c

all: $(LIB) $(BIN)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c src/*.h include/helper_core.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(SAN) -c $< -o $@

# Vendored as released: built without this project's warning rules.
$(BUILD)/yyjson.o: vendor/yyjson/yyjson.c vendor/yyjson/yyjson.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 $(SAN) -c $< -o $@

$(BUILD)/cli.o: shell/cli.c shell/default_profile.h shell/platform.h include/helper_core.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wno-missing-prototypes $(SAN) -c $< -o $@

$(LIB): $(CORE_OBJS)
	rm -f $@
	ar rcs $@ $(CORE_OBJS)

# What differs between operating systems, behind shell/platform.h.
$(BUILD)/platform.o: shell/platform_$(PLATFORM).c shell/platform.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(SAN) -c $< -o $@

$(BIN): $(BUILD)/cli.o $(BUILD)/platform.o $(LIB)
	$(CC) $(SAN) -o $@ $(BUILD)/cli.o $(BUILD)/platform.o $(LIB) -lm

test: $(BIN) $(FAKE)
	sh tests/run.sh $(BIN)
	sh tests/shell/run.sh $(FAKE) $(BIN)

check: $(CORE_OBJS)
	sh tools/check_symbols.sh $(BUILD)

sanitize:
	$(MAKE) BUILD=build-san SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer" test

FUZZ_SAN := -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
fuzz:
	$(MAKE) BUILD=build-fuzz SAN="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" $(CORE_OBJS:$(BUILD)/%=build-fuzz/%)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wno-missing-prototypes $(FUZZ_SAN) -Ishell -o build-fuzz/fuzz_send \
		fuzz/fuzz_send.c $(CORE_OBJS:$(BUILD)/%=build-fuzz/%) -lm


$(FAKE): $(SHELL_SRC) shell/*.h $(LIB)
	$(CC) $(CPPFLAGS) -Ishell -DHELPER_CHAT $(CFLAGS) $(WARN) -Wno-missing-prototypes $(SAN) \
		-o $@ $(SHELL_SRC) $(LIB) -lm

shell-test: $(FAKE) $(BIN)
	sh tests/shell/run.sh $(FAKE) $(BIN)

JOBS ?= 4
chat:
	cmake -S shell -B build-chat -DCMAKE_BUILD_TYPE=Release
	cmake --build build-chat --target helper -j $(JOBS)

clean:
	rm -rf build build-san build-fuzz

FUZZ_TIME ?= 600
fuzz-run: fuzz
	sh tools/fuzz_seeds.sh build-fuzz/seeds
	mkdir -p build-fuzz/corpus build-fuzz/crashes
	./build-fuzz/fuzz_send -max_total_time=$(FUZZ_TIME) -max_len=65536 -dict=fuzz/messages.dict \
		-artifact_prefix=build-fuzz/crashes/ -print_final_stats=1 build-fuzz/corpus build-fuzz/seeds

.PHONY: all test check sanitize fuzz fuzz-run chat clean shell-test
