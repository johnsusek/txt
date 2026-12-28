#include "query/query.hpp"
#include "text/utf8.hpp"

#include <algorithm>
#include <filesystem>

namespace txt {

namespace fs = std::filesystem;

// One piece of a glob: text to match as written, * and ? inside one folder, **/ for any number of whole folders, ** for anything, or a set.
struct Piece {
  enum class Kind { text, star, one, folders, anything, set } kind;
  std::string text = {};
  std::vector<std::pair<char32_t, char32_t>> ranges = {};
  bool negated = false;
};

using Glob = std::vector<Piece>;

// Where the set that opens at index closes, or npos when nothing does. A ] right after [ or [! is one of its members.
static size_t setEnd(std::string_view glob, size_t index) {
  index++;

  if (index < glob.size() && (glob[index] == '!' || glob[index] == '^')) index++;

  if (index < glob.size() && glob[index] == ']') index++;

  return glob.find(']', index);
}

// Expands {a,b} into one glob per choice, braces inside braces too, skipping sets. False for a bad pattern, one with a brace left open or too many choices.
static bool expandBraces(const std::string& glob, std::vector<std::string>& globs) {
  size_t open = std::string::npos;
  size_t depth = 0;
  std::vector<size_t> commas;

  for (size_t index = 0; index < glob.size(); index++) {
    char character = glob[index];
    size_t close = character == '[' ? setEnd(glob, index) : std::string::npos;

    if (close != std::string::npos) {
      index = close;
    } else if (character == '{' && depth++ == 0) {
      open = index;
    } else if (character == ',' && depth == 1) {
      commas.push_back(index);
    } else if (character == '}' && depth > 0) {
      depth--;

      if (depth > 0) continue;

      commas.push_back(index);
      size_t from = open + 1;

      for (size_t comma : commas) {
        if (!expandBraces(glob.substr(0, open) + glob.substr(from, comma - from) + glob.substr(index + 1), globs)) return false;

        from = comma + 1;
      }

      return true;
    }
  }

  // Brace choices multiply, so a pattern that names this many paths is no glob anyone meant.
  if (depth > 0 || globs.size() >= 4096) return false;

  globs.push_back(glob);
  return true;
}

// Splits a glob without braces into its pieces. A [ that nothing closes is text. False for a bad pattern, one with a set that runs backwards, as [z-a] does.
static bool splitPieces(std::string_view glob, Glob& result) {
  auto text = [&](std::string_view part) {
    if (result.empty() || result.back().kind != Piece::Kind::text) result.push_back({.kind = Piece::Kind::text});

    result.back().text += part;
  };

  for (size_t index = 0; index < glob.size(); index++) {
    char character = glob[index];
    size_t close = character == '[' ? setEnd(glob, index) : std::string::npos;

    if (glob.substr(index).starts_with("**/")) {
      result.push_back({.kind = Piece::Kind::folders});
      index += 2;
    } else if (glob.substr(index).starts_with("**")) {
      result.push_back({.kind = Piece::Kind::anything});
      index++;
    } else if (character == '*') {
      result.push_back({.kind = Piece::Kind::star});
    } else if (character == '?') {
      result.push_back({.kind = Piece::Kind::one});
    } else if (close != std::string::npos) {
      Piece set{.kind = Piece::Kind::set};
      size_t position = index + 1;
      set.negated = glob[position] == '!' || glob[position] == '^';
      position += set.negated ? 1 : 0;

      while (position < close) {
        char32_t low = nextPoint(glob, position);
        char32_t high = low;

        if (glob[position] == '-' && position + 1 < close) {
          position++;
          high = nextPoint(glob, position);
        }

        if (low > high) return false;

        set.ranges.push_back({low, high});
      }

      result.push_back(set);
      index = close;
    } else {
      text(glob.substr(index, 1));
    }
  }

  return true;
}

// Whether the path from byte at on fits the glob from piece index on. No piece but ** takes a /, and a negated set takes none either.
// failed marks each * or ** already tried from a byte in vain, one entry per piece and byte. Without it a glob of many stars tries every
// way to split a long name among them, and five stars on a name of 200 characters take minutes.
static bool fits(const Glob& glob, size_t index, std::string_view path, size_t at, std::vector<bool>& failed) {
  if (index == glob.size()) return at == path.size();

  const Piece& piece = glob[index];
  size_t tried = index * (path.size() + 1) + at;

  if (piece.kind == Piece::Kind::text) return path.substr(at).starts_with(piece.text) && fits(glob, index + 1, path, at + piece.text.size(), failed);

  if (failed[tried]) return false;

  if (piece.kind == Piece::Kind::folders) {
    for (size_t from = at;; from++) {
      if (fits(glob, index + 1, path, from, failed)) return true;

      from = path.find('/', from);

      if (from != std::string_view::npos) continue;

      failed[tried] = true;
      return false;
    }
  }

  if (piece.kind == Piece::Kind::anything || piece.kind == Piece::Kind::star) {
    for (size_t from = at;;) {
      if (fits(glob, index + 1, path, from, failed)) return true;

      if (from == path.size() || (piece.kind == Piece::Kind::star && path[from] == '/')) {
        failed[tried] = true;
        return false;
      }

      nextPoint(path, from);
    }
  }

  if (at == path.size() || path[at] == '/') return false;

  char32_t point = nextPoint(path, at);

  if (piece.kind == Piece::Kind::set) {
    bool member = std::ranges::any_of(piece.ranges, [&](const std::pair<char32_t, char32_t>& range) { return point >= range.first && point <= range.second; });

    if (member == piece.negated) return false;
  }

  return fits(glob, index + 1, path, at, failed);
}

// What stays the same through one walk: the globs its files have to fit, where they go, the .gitignore rules of the folders it is inside,
// and the marks fits keeps, reused from file to file.
struct Walk {
  bool trimDot;
  const std::vector<Glob>* globs;
  std::vector<PlaceFile>& files;
  std::string& error;
  std::vector<IgnoreRule> rules = {};
  std::vector<bool> failed = {};
};

// Walks a folder for files, skipping hidden folders, node_modules, links to folders below it and what a .gitignore names. A depth of 0 has no limit.
// A folder this process may not open, or one deleted since it was listed, is passed over; any other that cannot be listed fails the walk,
// so a find never gives part of a tree as all of it.
// resolved is the folder's own path with links followed. A file's resolved path is built from it, so only a link needs a lookup.
// below is the way from the folder the walk started in down to this one, ending in a slash.
static bool walk(Walk& state, const std::string& folder, const fs::path& resolved, const std::string& below, size_t depth) {
  std::error_code failure;
  fs::directory_iterator iterator(folder, failure);
  size_t held = state.rules.size();

  loadIgnore(folder, "", below.size(), state.rules);

  for (; !failure && iterator != fs::directory_iterator(); iterator.increment(failure)) {
    const fs::directory_entry& entry = *iterator;
    std::string name = entry.path().filename().string();
    std::string path = entry.path().string();

    // A link that leads nowhere is neither a folder nor a file, and its error is no failure of the walk.
    std::error_code broken;

    if (entry.is_directory(broken)) {
      bool skipped = name[0] == '.' || name == "node_modules" || depth == 1 || entry.is_symlink(broken) || ignored(state.rules, below + name, name, true);

      if (!skipped && !walk(state, path, resolved / name, below + name + "/", depth > 0 ? depth - 1 : 0)) return false;

      continue;
    }

    if (!entry.is_regular_file(broken) || ignored(state.rules, below + name, name, false)) continue;

    if (state.trimDot && path.starts_with("./")) path = path.substr(2);

    auto fitsPath = [&](const Glob& glob) {
      state.failed.assign(glob.size() * (path.size() + 1), false);
      return fits(glob, 0, path, 0, state.failed);
    };

    if (state.globs && std::ranges::none_of(*state.globs, fitsPath)) continue;

    state.files.push_back({path, entry.is_symlink(broken) ? fs::canonical(entry.path(), broken).string() : (resolved / name).string()});
  }

  state.rules.resize(held);

  bool closed = failure == std::errc::permission_denied || failure == std::errc::operation_not_permitted;
  bool deleted = failure == std::errc::no_such_file_or_directory;

  if (!failure || closed || deleted) return true;

  state.error = folder + ": cannot list: " + failure.message();
  return false;
}

// Walks from a folder named in a place. It is walked even where a .gitignore names it, since the rules are tested only on what is below it.
static bool walkFrom(const std::string& base, size_t depth, bool trimDot, const std::vector<Glob>* globs, std::vector<PlaceFile>& files, std::string& error) {
  std::error_code failure;
  fs::path resolved = fs::canonical(base, failure);
  Walk state{trimDot, globs, files, error};

  loadIgnoreAbove(resolved.string(), state.rules);
  return walk(state, base, resolved, "", depth);
}

bool expandPlace(const std::string& place, std::vector<PlaceFile>& files, std::string& error) {
  std::error_code failure;

  // A place that is there as written is taken as written, so a folder named [id] is no pattern.
  if (fs::is_directory(place, failure)) return walkFrom(place, 0, false, nullptr, files, error);

  if (fs::is_regular_file(place, failure)) {
    files.push_back({place, fs::canonical(place, failure).string()});
    return true;
  }

  // The walk builds paths with one / between folders, so the pattern's runs of them become one too.
  std::string pattern;

  for (char character : place) {
    if (character != '/' || !pattern.ends_with('/')) pattern += character;
  }

  size_t glob = pattern.find_first_of("*?[{");

  if (glob == std::string::npos) {
    error = place + ": no such file or folder";
    return false;
  }

  // The folders before the first glob character are walked from; the rest of the pattern sets how deep.
  size_t cut = pattern.rfind('/', glob);
  std::string base = cut == std::string::npos ? "." : pattern.substr(0, std::max<size_t>(cut, 1));
  std::string rest = cut == std::string::npos ? pattern : pattern.substr(cut + 1);
  size_t depth = rest.find("**") != std::string::npos ? 0 : std::ranges::count(rest, '/') + 1;
  std::vector<std::string> expanded;
  bool valid = expandBraces(pattern, expanded);
  std::vector<Glob> globs(expanded.size());

  for (size_t index = 0; valid && index < expanded.size(); index++) {
    valid = splitPieces(expanded[index], globs[index]);
  }

  if (!valid) {
    error = place + ": bad pattern";
    return false;
  }

  size_t before = files.size();

  if (!walkFrom(base, depth, cut == std::string::npos, &globs, files, error)) return false;

  if (files.size() == before) error = place + " matches no file";

  return error.empty();
}

}
