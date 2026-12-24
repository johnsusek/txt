os := $(shell uname -s | tr A-Z a-z)
out ?= build
sources := $(wildcard src/*/*.cpp) $(wildcard src/platform/$(os)/*.cpp)
vendored := $(wildcard vendor/quickjs/*.c)
objects := $(sources:src/%.cpp=$(out)/%.o) $(vendored:vendor/%.c=$(out)/vendor/%.o)

# libc++ on every platform, since its std::regex gives up on runaway patterns where libstdc++ runs forever.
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

.PHONY: test
