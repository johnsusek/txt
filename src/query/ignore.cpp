#include "query/query.hpp"

#include <filesystem>
#include <fstream>
#include <string_view>

namespace txt {

namespace fs = std::filesystem;

// Matches a .gitignore pattern against a path: * and ? stay inside one folder, **/ crosses any number of them, a trailing ** takes all that is left,
// and a \ takes the character after it as written.
static bool globMatch(std::string_view pattern, std::string_view text) {
  while (!pattern.empty()) {
    if (pattern.starts_with("**/")) {
      size_t start = 0;

      while (!globMatch(pattern.substr(3), text.substr(start))) {
        size_t slash = text.find('/', start);

        if (slash == std::string_view::npos) return false;

        start = slash + 1;
      }

      return true;
    }

    if (pattern == "**") return true;

    if (pattern[0] == '*') {
      size_t length = 0;

      while (!globMatch(pattern.substr(1), text.substr(length))) {
        if (length == text.size() || text[length] == '/') return false;

        length++;
      }

      return true;
    }

    if (text.empty()) return false;

    size_t close = pattern[0] == '[' ? pattern.find(']', 2) : std::string_view::npos;

    if (close != std::string_view::npos) {
      bool negated = pattern[1] == '!' || pattern[1] == '^';
      bool inside = false;

      for (size_t position = negated ? 2 : 1; position < close; position++) {
        if (position + 2 < close && pattern[position + 1] == '-') {
          inside |= text[0] >= pattern[position] && text[0] <= pattern[position + 2];
          position += 2;
        } else {
          inside |= text[0] == pattern[position];
        }
      }

      if (inside == negated || text[0] == '/') return false;

      pattern.remove_prefix(close + 1);
      text.remove_prefix(1);
      continue;
    }

    bool escaped = pattern[0] == '\\' && pattern.size() > 1;

    if (escaped) pattern.remove_prefix(1);

    bool any = !escaped && pattern[0] == '?' && text[0] != '/';

    if (!any && pattern[0] != text[0]) return false;

    pattern.remove_prefix(1);
    text.remove_prefix(1);
  }

  return text.empty();
}

void loadIgnore(const std::string& folder, const std::string& lead, size_t strip, std::vector<IgnoreRule>& rules) {
  std::ifstream input(folder + "/.gitignore");
  std::string line;

  while (std::getline(input, line)) {
    while (!line.empty() && (line.back() == '\r' || (line.back() == ' ' && !line.ends_with("\\ ")))) {
      line.pop_back();
    }

    if (line.empty() || line[0] == '#') continue;

    IgnoreRule rule;
    rule.lead = lead;
    rule.strip = strip;
    rule.negated = line[0] == '!';

    if (rule.negated) line.erase(0, 1);

    rule.folderOnly = line.ends_with('/');

    if (rule.folderOnly) line.pop_back();

    // A pattern with a slash before its end is held to the folder of its .gitignore; any other matches a name at any depth.
    rule.anchored = line.find('/') != std::string::npos;

    if (line.starts_with('/')) line.erase(0, 1);

    if (line.empty()) continue;

    rule.pattern = line;
    rules.push_back(rule);
  }
}

void loadIgnoreAbove(const std::string& start, std::vector<IgnoreRule>& rules) {
  std::error_code failure;
  std::vector<fs::path> above;
  fs::path folder = start;

  while (!fs::exists(folder / ".git", failure)) {
    if (!folder.has_relative_path()) return;

    folder = folder.parent_path();
    above.push_back(folder);
  }

  for (size_t index = above.size(); index-- > 0;) {
    loadIgnore(above[index].string(), fs::path(start).lexically_relative(above[index]).string() + "/", 0, rules);
  }
}

bool ignored(const std::vector<IgnoreRule>& rules, const std::string& below, const std::string& name, bool folder) {
  bool result = false;

  for (const IgnoreRule& rule : rules) {
    if (rule.folderOnly && !folder) continue;

    if (rule.anchored ? globMatch(rule.pattern, rule.lead + below.substr(rule.strip)) : globMatch(rule.pattern, name)) result = !rule.negated;
  }

  return result;
}

}
