#include "query/query.hpp"

#include <algorithm>
#include <filesystem>
#include <regex>

namespace fs = std::filesystem;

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

// Walks a folder for files, skipping hidden folders, node_modules and links to folders below it. A depth of 0 has no limit.
// A folder this process may not open, or one deleted since it was listed, is passed over; any other that cannot be listed fails the walk,
// so a find never gives part of a tree as all of it.
// resolved is the folder's own path with links followed. A file's resolved path is built from it, so only a link needs a lookup.
static bool walk(const std::string& folder, const fs::path& resolved, size_t depth, bool trimDot, const std::regex* pattern, std::vector<PlaceFile>& files, std::string& error) {
  std::error_code failure;
  fs::directory_iterator iterator(folder, failure);

  for (; !failure && iterator != fs::directory_iterator(); iterator.increment(failure)) {
    const fs::directory_entry& entry = *iterator;
    std::string name = entry.path().filename().string();
    std::string path = entry.path().string();

    // A link that leads nowhere is neither a folder nor a file, and its error is no failure of the walk.
    std::error_code broken;

    if (entry.is_directory(broken)) {
      bool skipped = name[0] == '.' || name == "node_modules" || depth == 1 || entry.is_symlink(broken);

      if (!skipped && !walk(path, resolved / name, depth > 0 ? depth - 1 : 0, trimDot, pattern, files, error)) return false;

      continue;
    }

    if (!entry.is_regular_file(broken)) continue;

    if (trimDot && path.rfind("./", 0) == 0) path = path.substr(2);

    if (pattern && !std::regex_match(path, *pattern)) continue;

    files.push_back({path, entry.is_symlink(broken) ? fs::canonical(entry.path(), broken).string() : (resolved / name).string()});
  }

  if (!failure || failure == std::errc::permission_denied || failure == std::errc::operation_not_permitted || failure == std::errc::no_such_file_or_directory) return true;

  error = folder + ": cannot list: " + failure.message();
  return false;
}

bool expandPlace(const std::string& place, std::vector<PlaceFile>& files, std::string& error) {
  std::error_code failure;

  // A place that is there as written is taken as written, so a folder named [id] is no pattern.
  if (fs::is_directory(place, failure)) return walk(place, fs::canonical(place, failure), 0, false, nullptr, files, error);

  if (fs::is_regular_file(place, failure)) {
    files.push_back({place, fs::canonical(place, failure).string()});
    return true;
  }

  size_t glob = place.find_first_of("*?[{");

  if (glob == std::string::npos) {
    error = place + ": no such file or folder";
    return false;
  }

  // The folders before the first glob character are walked from; the rest of the pattern sets how deep.
  size_t cut = place.rfind('/', glob);
  std::string base = cut == std::string::npos ? "." : place.substr(0, std::max<size_t>(cut, 1));
  std::string rest = cut == std::string::npos ? place : place.substr(cut + 1);
  size_t depth = rest.find("**") != std::string::npos ? 0 : std::count(rest.begin(), rest.end(), '/') + 1;
  size_t before = files.size();

  // A brace left open or a set like [z-a] makes a regex that will not compile, and a match can run out of steps.
  try {
    std::regex pattern(globRegex(place));

    if (!walk(base, fs::canonical(base, failure), depth, cut == std::string::npos, &pattern, files, error)) return false;
  } catch (const std::regex_error&) {
    files.resize(before);
    error = place + ": bad pattern";
    return false;
  }

  if (files.size() == before) error = place + " matches no file";

  return error.empty();
}
