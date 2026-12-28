#pragma once

#include "spec/spec.hpp"

#include "seen/seen.hpp"

#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

// How many lines a find, an outline or the seams of one call print, and how many characters of each line.
constexpr size_t printLimit = 200;
constexpr size_t widthLimit = 300;

// Prints a numbered line, cut at widthLimit, and returns whether it printed whole. A cut line is not all the caller saw, so it stays unread.
bool printLine(std::ostream& output, size_t number, const std::string& line);

// A file a place holds: its name as the place gives it, which a reply shows, and the path it resolves to, links followed.
struct PlaceFile {
  std::string name;
  std::string resolved;
};

// Expands a find's place into the files it names.
[[nodiscard]] bool expandPlace(const std::string& place, std::vector<PlaceFile>& files, std::string& error);

// One line of a .gitignore. A walk tests a path by its place below the folder the walk started in: strip is how much of that lies above
// the rule's own folder, and lead, for a rule from a folder above the start, is the way from that folder down to it.
struct IgnoreRule {
  std::string pattern;
  std::string lead;
  size_t strip = 0;
  bool negated = false;
  bool folderOnly = false;
  bool anchored = false;
};

// Adds the rules of the .gitignore in a folder, if it has one.
void loadIgnore(const std::string& folder, const std::string& lead, size_t strip, std::vector<IgnoreRule>& rules);

// Adds the rules of the folders above start, from the one that holds .git down. Outside a repository there are none.
void loadIgnoreAbove(const std::string& start, std::vector<IgnoreRule>& rules);

// Whether the rules leave out a file or folder. The last rule that matches decides, and one that starts with ! takes it back in.
[[nodiscard]] bool ignored(const std::vector<IgnoreRule>& rules, const std::string& below, const std::string& name, bool folder);

// Runs work(index) on worker threads for every index below count, and take(index) on the calling thread for each index in order, once its work is done.
// work returns how many bytes it left for its take to hold. The workers stay near the last index taken, and once those bytes pass a limit they start only the index
// the caller waits for, which bounds what the caller holds for the ones not taken yet. A take that returns false ends the run, and so does this.
bool runOrdered(size_t count, const std::function<size_t(size_t)>& work, const std::function<bool(size_t)>& take);

// The numbers of the lines inside ranges that outline a document: in a Markdown file its headings, and in any other the lines that open
// an indented block and start with neither a closing bracket nor a control word. Only the two shallowest depths found there are kept.
[[nodiscard]] std::vector<size_t> outline(const Document& document, const std::vector<Range>& ranges);

// How many lines a find with +block prints for one match at most.
constexpr size_t blockLimit = 40;

// The largest indented block around a line that runs to blockLimit lines at most, or the line alone when none does.
[[nodiscard]] Range block(const Document& document, size_t number);

// Runs a spec's reads and finds in order, writing what they show to output and recording it in seen.
// found[index] holds what the query at that index matched, and passed[index] whether it ran without failing. Returns false if any of them failed; the rest still run.
[[nodiscard]] bool runQueries(const std::vector<Query>& queries, Seen& seen, std::ostream& output, std::vector<std::vector<Found>>& found, std::vector<bool>& passed);
