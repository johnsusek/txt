os := $(shell uname -s | tr A-Z a-z)
out ?= build
sources := $(wildcard src/*/*.cpp) $(wildcard src/platform/$(os)/*.cpp)
vendored := $(wildcard vendor/quickjs/*.c)
objects := $(sources:src/%.cpp=$(out)/%.o) $(vendored:vendor/%.c=$(out)/vendor/%.o)

# libc++ on every platform, which the static Linux build links with libc++abi.
stdlib := -stdlib=libc++

$(out)/txt: $(objects)
	clang++ $(stdlib) -pthread $(flags) $(LDFLAGS) -o $@ $(objects)

$(out)/%.o: src/%.cpp
	mkdir -p $(dir $@)
	clang++ $(stdlib) -pthread $(flags) -std=c++20 -O2 -Wall -Wextra -Isrc -isystem vendor -MMD -c -o $@ $<

# QuickJS's regex engine, built as its own C with its warnings left to upstream.
$(out)/vendor/%.o: vendor/%.c
	mkdir -p $(dir $@)
	clang $(flags) -O2 -w -MMD -c -o $@ $<

-include $(objects:.o=.d)

test: $(out)/txt
	TXT=$(abspath $(out)/txt) bash tests/run.sh

# libFuzzer targets in fuzz/, built with Homebrew's LLVM since Apple's clang ships no fuzzer runtime. Each runs for seconds, keeping its corpus
# in build/fuzz/corpus and any input that fails or runs slow in build/fuzz/found.
llvm ?= /opt/homebrew/opt/llvm/bin
fuzzed := $(out)/fuzz
fuzzers := $(patsubst fuzz/%.cpp,$(fuzzed)/%,$(wildcard fuzz/*.cpp))
seconds ?= 60
sanitizers := -fsanitize=address,undefined -fno-sanitize-recover=all -g -O1
fuzzObjects := $(patsubst src/%.cpp,$(fuzzed)/objects/%.o,$(filter-out src/server/%,$(sources))) $(vendored:vendor/%.c=$(fuzzed)/objects/vendor/%.o)

fuzz: $(fuzzers)
	for name in $(notdir $(fuzzers)); do \
	  mkdir -p $(fuzzed)/corpus/$$name $(fuzzed)/found/$$name && \
	  $(fuzzed)/$$name -max_total_time=$(seconds) -print_final_stats=1 -artifact_prefix=$(fuzzed)/found/$$name/ $(fuzzed)/corpus/$$name || exit 1; \
	done

$(fuzzers): $(fuzzed)/%: fuzz/%.cpp fuzz/harness.hpp $(fuzzObjects)
	$(llvm)/clang++ -std=c++20 $(sanitizers) -fsanitize=fuzzer -Isrc -isystem vendor -o $@ $< $(fuzzObjects)

$(fuzzed)/objects/%.o: src/%.cpp
	mkdir -p $(dir $@)
	$(llvm)/clang++ -std=c++20 $(sanitizers) -fsanitize=fuzzer-no-link -DTXT_POLL_LIMIT=100 -Isrc -isystem vendor -MMD -c -o $@ $<

$(fuzzed)/objects/vendor/%.o: vendor/%.c
	mkdir -p $(dir $@)
	$(llvm)/clang $(sanitizers) -fsanitize=fuzzer-no-link -w -MMD -c -o $@ $<

-include $(fuzzObjects:.o=.d)

.PHONY: test fuzz
