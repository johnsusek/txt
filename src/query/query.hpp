#pragma once

#include "spec/spec.hpp"

#include "seen/seen.hpp"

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
bool expandPlace(const std::string& place, std::vector<PlaceFile>& files, std::string& error);

// The numbers of the lines inside ranges that outline a document: in a Markdown file its headings, and in any other the lines that open
// an indented block and start with neither a closing bracket nor a control word. Only the two shallowest depths found there are kept.
std::vector<size_t> outline(const Document& document, const std::vector<Range>& ranges);

// Runs a spec's reads and finds in order, writing what they show to output and recording it in seen.
// found[index] holds what the query at that index matched, and passed[index] whether it ran without failing. Returns false if any of them failed; the rest still run.
bool runQueries(const std::vector<Query>& queries, Seen& seen, std::ostream& output, std::vector<std::vector<Found>>& found, std::vector<bool>& passed);
