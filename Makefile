os := $(shell uname -s | tr A-Z a-z)
out ?= build
sources := $(wildcard src/*/*.cpp) $(wildcard src/platform/$(os)/*.cpp)
vendored := $(wildcard vendor/quickjs/*.c)
objects := $(sources:src/%.cpp=$(out)/%.o) $(vendored:vendor/%.c=$(out)/vendor/%.o)

# Errors for warnings in src and fuzz; vendor stays quiet through -isystem and -w.
warnings := -Wall -Wextra -Werror

# libc++ on every platform, which the static Linux build links with libc++abi.
stdlib := -stdlib=libc++

$(out)/txt: $(objects)
	clang++ $(stdlib) -pthread $(flags) $(LDFLAGS) -o $@ $(objects)

compile = clang++ $(stdlib) -pthread $(flags) -std=c++20 -O2 $(warnings) -Isrc -isystem vendor

$(out)/%.o: src/%.cpp
	mkdir -p $(dir $@)
	$(compile) -MMD -c -o $@ $<

# What clangd and clang-tidy read. Not built from -MJ, since Apple's clang records private flags there that Homebrew's clang-tidy refuses.
compile_commands.json:
	printf ',{"directory": "$(CURDIR)", "file": "%s", "command": "$(compile) -c %s"}\n' $(foreach source,$(sources),$(source) $(source)) | sed -e '1s/,/[/' -e '$$s/$$/]/' > $@

# QuickJS's regex engine, built as its own C with its warnings left to upstream.
$(out)/vendor/%.o: vendor/%.c
	mkdir -p $(dir $@)
	clang $(flags) -O2 -w -MMD -c -o $@ $<

-include $(objects:.o=.d)

# update=1 rewrites the golden cases from what the server does, and case=edit/range runs only the cases under that path.
test: $(out)/txt
	TXT=$(abspath $(out)/txt) UPDATE=$(update) CASE=$(case) bash tests/test.sh

# The same tests against a server built with ASan and UBSan.
sanitize:
	$(MAKE) test out=$(out)/sanitized flags="$(sanitizers)"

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
	$(llvm)/clang++ -std=c++20 $(warnings) $(sanitizers) -fsanitize=fuzzer -Isrc -isystem vendor -o $@ $< $(fuzzObjects)

$(fuzzed)/objects/%.o: src/%.cpp
	mkdir -p $(dir $@)
	$(llvm)/clang++ -std=c++20 $(warnings) $(sanitizers) -fsanitize=fuzzer-no-link -DTXT_POLL_LIMIT=100 -Isrc -isystem vendor -MMD -c -o $@ $<

$(fuzzed)/objects/vendor/%.o: vendor/%.c
	mkdir -p $(dir $@)
	$(llvm)/clang $(sanitizers) -fsanitize=fuzzer-no-link -w -MMD -c -o $@ $<

-include $(fuzzObjects:.o=.d)

# Formats src and fuzz by .clang-format, and checks src by .clang-tidy, both with Homebrew's LLVM.
format:
	$(llvm)/clang-format -i $(shell find src fuzz -name '*.[ch]pp')

lint: compile_commands.json
	$(llvm)/run-clang-tidy -clang-tidy-binary $(llvm)/clang-tidy -p . -quiet -warnings-as-errors='*'

# Mutation testing with Mull, whose plugin needs Homebrew's LLVM too. Every mutant runs against tests/test.sh, then each fuzz target replays its
# corpus from make fuzz. They share one cache, so a fuzz target only runs the mutants still alive, and the ones nothing kills land in $(report).
mull ?= $(HOME)/.local/mull
mutated := $(out)/mutate
report ?= $(mutated)/survivors.md
workers ?= $(shell sysctl -n hw.ncpu)
mullc := MULL_CONFIG=$(abspath mutate/mull.yml)
mullFlags := -fpass-plugin=$(mull)/lib/mull-ir-frontend-23 -g -grecord-command-line
mullRun := $(mullc) nice -n 15 $(mull)/bin/mull-runner --workers $(workers) --timeout 120000 --cache-path $(mutated)/cache.sqlite --reporters SQLite --report-dir $(mutated) --allow-surviving --no-output
mutatedFuzzers := $(patsubst fuzz/%.cpp,$(mutated)/fuzz/%,$(wildcard fuzz/*.cpp))
mutatedObjects := $(objects:$(out)/%=$(mutated)/objects/%)
mutatedFuzzObjects := $(fuzzObjects:$(fuzzed)/objects/%=$(mutated)/fuzz/objects/%)

mutate: $(mutated)/txt $(mutatedFuzzers)
	rm -f $(mutated)/cache.sqlite $(mutated)/*.sqlite
	rm -rf $(mutated)/crashes && mkdir -p $(mutated)/crashes
	TXT=$(abspath $(mutated)/txt) $(mullRun) --report-name run --test-program bash $(mutated)/txt -- $(abspath tests/test.sh)
	for name in $(notdir $(mutatedFuzzers)); do \
	  test -d $(fuzzed)/corpus/$$name || { echo "no corpus for $$name: run make fuzz first"; exit 1; }; \
	  $(mullRun) --report-name $$name $(mutated)/fuzz/$$name -- -runs=0 -artifact_prefix=$(abspath $(mutated)/crashes)/ $(abspath $(fuzzed)/corpus/$$name) || exit 1; \
	done
	bash mutate/report.sh $(mutated)/run.sqlite $(mutatedFuzzers:$(mutated)/fuzz/%=$(mutated)/%.sqlite) > $(report)

$(mutated)/txt: $(mutatedObjects)
	$(llvm)/clang++ -pthread -o $@ $(mutatedObjects)

$(mutated)/objects/%.o: src/%.cpp mutate/mull.yml
	mkdir -p $(dir $@)
	$(mullc) $(llvm)/clang++ $(mullFlags) -std=c++20 -O0 -Isrc -isystem vendor -MMD -c -o $@ $<

$(mutated)/objects/vendor/%.o: vendor/%.c
	mkdir -p $(dir $@)
	$(llvm)/clang -O2 -w -MMD -c -o $@ $<

$(mutatedFuzzers): $(mutated)/fuzz/%: fuzz/%.cpp fuzz/harness.hpp $(mutatedFuzzObjects)
	$(llvm)/clang++ -std=c++20 $(sanitizers) -fsanitize=fuzzer -Isrc -isystem vendor -o $@ $< $(mutatedFuzzObjects)

$(mutated)/fuzz/objects/%.o: src/%.cpp mutate/mull.yml
	mkdir -p $(dir $@)
	$(mullc) $(llvm)/clang++ $(mullFlags) -std=c++20 $(sanitizers) -fsanitize=fuzzer-no-link -DTXT_POLL_LIMIT=100 -Isrc -isystem vendor -MMD -c -o $@ $<

$(mutated)/fuzz/objects/vendor/%.o: vendor/%.c
	mkdir -p $(dir $@)
	$(llvm)/clang $(sanitizers) -fsanitize=fuzzer-no-link -w -MMD -c -o $@ $<

-include $(mutatedObjects:.o=.d) $(mutatedFuzzObjects:.o=.d)

.PHONY: test sanitize fuzz format lint mutate compile_commands.json
