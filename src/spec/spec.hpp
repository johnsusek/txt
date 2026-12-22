#pragma once

#include <iosfwd>
#include <regex>
#include <string>
#include <vector>

enum class Kind { replace, insert, swap, swapAll, swapFound };

struct Edit {
  std::string label;
  Kind kind = Kind::replace;
  size_t start = 0;
  size_t end = 0;
  bool regex = false;
  bool hasLastGuard = false;
  std::string firstGuard;
  std::string lastGuard;
  std::vector<std::string> body;
  std::regex pattern;
};

// The edits for one file, or a whole new text for it. A path of % stands for every file the find numbered `find` matched.
struct FileEdits {
  std::string path;
  std::vector<Edit> edits;
  bool write = false;
  std::vector<std::string> body;
  size_t find = 0;
};

using Range = std::pair<size_t, size_t>;

struct Read {
  std::string path;
  std::vector<Range> ranges;
};

// A read or a find, run in spec order before any edit.
struct Query {
  bool find = false;
  std::vector<Read> reads;
  std::vector<std::string> paths;
  std::string text;
  bool regex = false;
  std::regex pattern;
};

struct Spec {
  std::vector<Query> queries;
  std::vector<FileEdits> files;
};

extern const char* usage;

std::string trimmed(const std::string& text);
bool parseLines(const std::string& token, Range& range);
bool compile(const std::string& text, std::regex& pattern, std::string& error);
bool readSpec(std::istream& input, Spec& spec, std::string& error);
