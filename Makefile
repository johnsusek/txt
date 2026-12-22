sources := $(wildcard src/*.cpp src/*/*.cpp)
headers := $(wildcard src/*/*.hpp)

build/txt: $(sources) $(headers)
	mkdir -p build
	clang++ -std=c++20 -O2 -Wall -Wextra -Isrc -o $@ $(sources)

test: build/txt
	bash tests/run.sh

.PHONY: test
