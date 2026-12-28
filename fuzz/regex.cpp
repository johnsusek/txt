// Compiles UTF-8 patterns and runs them over lines of any bytes. Matches stay in the line and in order, a search agrees with them,
// and the runs a regex keeps to pass over lines early never drop a match the full regex would find.
#include "text/regex.hpp"
#include "harness.hpp"

#include <fuzzer/FuzzedDataProvider.h>

namespace txt {

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
  FuzzedDataProvider data(bytes, size);
  std::string source = data.ConsumeRandomLengthString(64);
  std::string line = data.ConsumeRemainingBytesAsString();
  Regex regex;
  std::string error;

  if (!sendable(source) || !compileRegex(source, regex, error)) return 0;

  Regex plain = regex;
  plain.runs.clear();
  auto fail = [&](const std::string& why) { report(why, {{"regex", shown(source)}, {"line", shown(line)}}); };

  try {
    std::vector<Match> matches = regexMatches(regex, line);

    if (!regex.runs.empty() && matches != regexMatches(plain, line)) fail("the regex's runs changed its matches");

    if (regexSearch(regex, line) != !matches.empty()) fail("regexSearch disagrees with regexMatches");

    size_t end = 0;

    for (const Match& match : matches) {
      if (match[0].first < end || match[0].first > match[0].second || match[0].second > line.size()) fail("a match is out of order or past the line");

      end = match[0].second;

      for (const auto& [start, stop] : match) {
        if (start == std::string::npos && stop == std::string::npos) continue;

        if (start > stop || stop > line.size()) fail("a group is past the line");
      }

      substituted(regex, match, line, "[$&|$1|$<name>|$`|$'|$$|$99]");
    }
  } catch (const RegexFailure&) {
  }

  return 0;
}

}
