CC ?= cc
BUILD ?= build
CFLAGS ?= -O2 -g
SAN ?=
EXE :=
PLATFORM := posix
THREADS := -pthread
ifeq ($(OS),Windows_NT)
EXE := .exe
PLATFORM := windows
THREADS :=
endif

YYJSON_FLAGS := -DYYJSON_DISABLE_FILE=1 -DYYJSON_DISABLE_INCR_READER=1 -DYYJSON_DISABLE_UTILS=1 \
                -DYYJSON_DISABLE_NON_STANDARD=1
SQLITE_FLAGS := -DSQLITE_ENABLE_FTS5 -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DEFAULT_MEMSTATUS=0 \
                -DSQLITE_DQS=0 -DSQLITE_OMIT_DEPRECATED -DSQLITE_OMIT_SHARED_CACHE
CPPFLAGS += -Iinclude -Isrc -isystem vendor/yyjson $(YYJSON_FLAGS)
WARN := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Werror

PURE := arena plan registry reclaim update
BOUNDARY := codec abi
CORE_OBJS := $(addprefix $(BUILD)/,$(addsuffix .o,$(PURE) $(BOUNDARY))) $(BUILD)/yyjson.o
LIB := $(BUILD)/libhelpercore.a
BIN := $(BUILD)/helper$(EXE)
FAKE := $(BUILD)/helper-fake$(EXE)
SHELL_SRC := shell/cli.c shell/chat_mode.c shell/commands.c shell/messages.c shell/screen.c shell/settings.c shell/markup.c shell/tools.c shell/store.c shell/editor.c shell/fake_model.c shell/platform_$(PLATFORM).c

all: $(LIB) $(BIN)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c src/*.h include/helper_core.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(SAN) -c $< -o $@

$(BUILD)/yyjson.o: vendor/yyjson/yyjson.c vendor/yyjson/yyjson.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 $(SAN) -c $< -o $@

$(BUILD)/sqlite3.o: vendor/sqlite/sqlite3.c vendor/sqlite/sqlite3.h | $(BUILD)
	$(CC) $(SQLITE_FLAGS) $(CFLAGS) -w $(SAN) -c $< -o $@

$(BUILD)/cli.o: shell/cli.c shell/default_profile.h shell/platform.h include/helper_core.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wno-missing-prototypes $(SAN) -c $< -o $@

$(LIB): $(CORE_OBJS)
	rm -f $@
	ar rcs $@ $(CORE_OBJS)

$(BUILD)/platform.o: shell/platform_$(PLATFORM).c shell/platform.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(SAN) -c $< -o $@

$(BIN): $(BUILD)/cli.o $(BUILD)/platform.o $(LIB)
	$(CC) $(SAN) -o $@ $(BUILD)/cli.o $(BUILD)/platform.o $(LIB) -lm $(THREADS)

EDITOR_TEST := $(BUILD)/editor_test$(EXE)
$(EDITOR_TEST): tests/editor/editor_test.c shell/editor.c shell/editor.h
	$(CC) $(CPPFLAGS) -Ishell $(CFLAGS) $(WARN) $(SAN) -o $@ tests/editor/editor_test.c shell/editor.c

PREFIX := $(BUILD)/check_prefix$(EXE)

$(PREFIX): tools/check_prefix.c $(BUILD)/yyjson.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wno-missing-prototypes $(SAN) -o $@ tools/check_prefix.c $(BUILD)/yyjson.o

test: $(BIN) $(FAKE) $(PREFIX) $(EDITOR_TEST)
	sh tests/run.sh $(BIN)
	sh tests/shell/run.sh $(FAKE) $(BIN)
	$(PREFIX) tests/expected/*.txt
	$(EDITOR_TEST) && echo "ok   editor"

check: $(CORE_OBJS)
	sh tools/check_symbols.sh $(BUILD)

sanitize:
	$(MAKE) BUILD=build/san SAN="-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer" test

FUZZ_SAN := -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
LLVM_CLANG = $(firstword $(wildcard /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang \
	$(HOME)/.local/share/llvm-*/bin/clang))
MAC_SDK = $(shell xcrun --show-sdk-path 2>/dev/null)
FUZZ_CC ?= $(if $(LLVM_CLANG),$(LLVM_CLANG)$(if $(MAC_SDK), -isysroot $(MAC_SDK)),$(CC))
fuzz:
	$(MAKE) BUILD=build/fuzz CC="$(FUZZ_CC)" SAN="-fsanitize=fuzzer-no-link,address,undefined -fno-sanitize-recover=all" $(CORE_OBJS:$(BUILD)/%=build/fuzz/%)
	$(FUZZ_CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -Wno-missing-prototypes $(FUZZ_SAN) -Ishell -o build/fuzz/fuzz_send \
		fuzz/fuzz_send.c $(CORE_OBJS:$(BUILD)/%=build/fuzz/%) -lm

$(FAKE): $(SHELL_SRC) shell/*.h $(LIB) $(BUILD)/sqlite3.o
	$(CC) $(CPPFLAGS) -Ishell -isystem vendor/sqlite -DHELPER_CHAT $(CFLAGS) $(WARN) -Wno-missing-prototypes $(SAN) \
		-o $@ $(SHELL_SRC) $(BUILD)/sqlite3.o $(LIB) -lm $(THREADS)

shell-test: $(FAKE) $(BIN)
	sh tests/shell/run.sh $(FAKE) $(BIN)

JOBS ?= 4
chat:
	cmake -S shell -B build-chat -DCMAKE_BUILD_TYPE=Release
	cmake --build build-chat --target helper -j $(JOBS)

clean:
	rm -rf build

FUZZ_TIME ?= 600
fuzz-run: fuzz
	sh fuzz/seeds.sh build/fuzz/seeds
	mkdir -p build/fuzz/corpus build/fuzz/crashes
	./build/fuzz/fuzz_send -max_total_time=$(FUZZ_TIME) -max_len=65536 -dict=fuzz/messages.dict \
		-artifact_prefix=build/fuzz/crashes/ -print_final_stats=1 build/fuzz/corpus build/fuzz/seeds

TIDY ?= clang-tidy
FORMAT ?= clang-format
SDK_PATH := $(shell xcrun --show-sdk-path 2>/dev/null)
TIDY_FLAGS := -std=c11 -Iinclude -Isrc -Ishell -isystem vendor/yyjson -isystem vendor/sqlite -DHELPER_CHAT -DYYJSON_DISABLE_FILE=1 $(if $(SDK_PATH),-isysroot $(SDK_PATH))
LINT_SRC := $(filter-out shell/platform_windows.c,$(wildcard src/*.c shell/*.c fuzz/*.c tools/*.c tests/editor/*.c))
FORMAT_SRC := $(wildcard src/*.c src/*.h include/*.h shell/*.c shell/*.h shell/*.cpp fuzz/*.c tools/*.c tests/editor/*.c)

lint:
	$(TIDY) --quiet $(LINT_SRC) -- $(TIDY_FLAGS)

format:
	$(FORMAT) -i $(FORMAT_SRC)

format-check:
	$(FORMAT) --dry-run --Werror $(FORMAT_SRC)

.PHONY: all test check sanitize fuzz fuzz-run chat clean shell-test lint format format-check
