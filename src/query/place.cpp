#include "query/query.hpp"

#include <algorithm>
#include <filesystem>
#include <regex>

namespace fs = std::filesystem;

static bool hasGlob(const std::string& text) { return text.find_first_of("*?[{") != std::string::npos; }

// Turns a glob into a regex over a whole path: ** crosses folders, * and ? stay inside one, {a,b} picks one.
static std::string globRegex(const std::string& glob) {
  std::string result;
  bool braced = false;

  for (size_t index = 0; index < glob.size(); index++) {
    char character = glob[index];

    if (glob.compare(index, 3, "**/") == 0) {
      result += "(?:.*/)?";
      index += 2;
    } else if (glob.compare(index, 2, "**") == 0) {
      result += ".*";
      index++;
    } else if (character == '*') {
      result += "[^/]*";
    } else if (character == '?') {
      result += "[^/]";
    } else if (character == '[') {
      size_t close = glob.find(']', index + 2);

      if (close == std::string::npos) {
        result += "\\[";
        continue;
      }

      std::string set = glob.substr(index + 1, close - index - 1);

      if (set[0] == '!') set[0] = '^';

      // Older libc++ takes a backwards range like z-a as a set that matches nothing, so it is refused here on every version.
      for (size_t position = 1; position + 1 < set.size(); position++) {
        if (set[position] == '-' && set[position - 1] > set[position + 1]) throw std::regex_error(std::regex_constants::error_range);
      }

      result += "[" + set + "]";
      index = close;
    } else if (character == '{' && !braced) {
      braced = true;
      result += "(?:";
    } else if (character == '}' && braced) {
      braced = false;
      result += ")";
    } else if (character == ',' && braced) {
      result += "|";
    } else {
      if (std::string("\\^$.|+()[]{}").find(character) != std::string::npos) result += '\\';

      result += character;
    }
  }

  return result;
}

// Walks a folder for files, skipping hidden folders and node_modules below it. A depth of 0 has no limit.
static void walk(const std::string& base, size_t depth, bool trimDot, const std::regex* pattern, std::vector<std::string>& files) {
  std::error_code failure;
  fs::recursive_directory_iterator iterator(base, fs::directory_options::skip_permission_denied, failure);

  for (; !failure && iterator != fs::recursive_directory_iterator(); iterator.increment(failure)) {
    const fs::directory_entry& entry = *iterator;
    std::string name = entry.path().filename().string();

    if (entry.is_directory(failure)) {
      bool hidden = name[0] == '.' || name == "node_modules";
      bool deep = depth > 0 && static_cast<size_t>(iterator.depth()) + 1 >= depth;

      if (hidden || deep) iterator.disable_recursion_pending();

      continue;
    }

    if (!entry.is_regular_file(failure)) continue;

    std::string path = entry.path().string();

    if (trimDot && path.rfind("./", 0) == 0) path = path.substr(2);

    if (!pattern || std::regex_match(path, *pattern)) files.push_back(path);
  }
}

bool expandPlace(const std::string& place, std::vector<std::string>& files, std::string& error) {
  std::error_code failure;

  // A place that is there as written is taken as written, so a folder named [id] is no pattern.
  if (fs::is_directory(place, failure)) {
    walk(place, 0, false, nullptr, files);
    return true;
  }

  if (fs::is_regular_file(place, failure)) {
    files.push_back(place);
    return true;
  }

  if (!hasGlob(place)) {
    error = place + ": no such file or folder";
    return false;
  }

  // The folders before the first glob character are walked from; the rest of the pattern sets how deep.
  size_t cut = place.rfind('/', place.find_first_of("*?[{"));
  std::string base = cut == std::string::npos ? "." : place.substr(0, std::max<size_t>(cut, 1));
  std::string rest = cut == std::string::npos ? place : place.substr(cut + 1);
  size_t depth = rest.find("**") != std::string::npos ? 0 : std::count(rest.begin(), rest.end(), '/') + 1;
  size_t before = files.size();

  // A brace left open or a set like [z-a] makes a regex that will not compile, and a match can run out of steps.
  try {
    std::regex pattern(globRegex(place));
    walk(base, depth, cut == std::string::npos, &pattern, files);
  } catch (const std::regex_error&) {
    files.resize(before);
    error = place + ": bad pattern";
    return false;
  }

  if (files.size() == before) error = place + " matches no file";

  return error.empty();
}
