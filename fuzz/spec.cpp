// Parses any UTF-8 as a spec, split into blocks at each record separator: no crash, and a spec is taken exactly when no error is given.
#include "spec/spec.hpp"
#include "harness.hpp"

#include <sstream>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
  std::string text(reinterpret_cast<const char*>(bytes), size);

  if (!sendable(text)) return 0;

  std::istringstream input(text);
  std::vector<std::string> blocks;

  for (std::string block; std::getline(input, block, '\x1e');) blocks.push_back(block);

  Spec spec;
  std::string error;
  bool parsed = readSpec(blocks, spec, error);

  if (parsed == error.empty()) return 0;

  report("readSpec's result disagrees with its error", {{"spec", shown(text)}, {"parsed", parsed ? "yes" : "no"}, {"error", shown(error)}});
}
