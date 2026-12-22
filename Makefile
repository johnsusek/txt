sources := $(wildcard src/*/*.cpp)
objects := $(sources:src/%.cpp=build/%.o)

build/txt: $(objects)
	clang++ -o $@ $(objects)

build/%.o: src/%.cpp
	mkdir -p $(dir $@)
	clang++ -std=c++20 -O2 -Wall -Wextra -Isrc -isystem vendor -MMD -c -o $@ $<

-include $(objects:.o=.d)

test: build/txt
	bash tests/run.sh

.PHONY: test
