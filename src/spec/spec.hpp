#pragma once

#include <iosfwd>
#include <regex>
#include <string>
#include <vector>

enum class Kind { replace, insert, swap, swapAll, swapFound, swapBlock };

// A swapBlock holds the lines to find in body and the lines to put there in replacement. Once its place is found it becomes a replace.
struct Edit {
  std::string label;
  Kind kind = Kind::replace;
  size_t start = 0;
  size_t end = 0;
  bool regex = false;
  bool guarded = false;
  bool hasLastGuard = false;
  std::string firstGuard;
  std::string lastGuard;
  std::vector<std::string> body;
  std::vector<std::string> replacement;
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

// A read of one file or a find in one place, run in spec order before any edit.
struct Query {
  bool find = false;
  Read read;
  std::string place;
  std::string text;
  bool regex = false;
  std::regex pattern;
  size_t context = 0;
};

struct Spec {
  std::vector<Query> queries;
  std::vector<FileEdits> files;
};

// How to write a spec, given to clients as the tool's description.
extern const char* usage;

std::string trimmed(const std::string& text);
bool readSpec(std::istream& input, Spec& spec, std::string& error);
