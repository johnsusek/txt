#pragma once

#include "document/document.hpp"
#include "seen/seen.hpp"
#include "spec/spec.hpp"

#include <cstdint>
#include <iosfwd>
#include <span>

namespace txt {

// One place on a line that holds a swap's old text, and the text that goes there.
struct Hit {
  size_t position;
  size_t length;
  std::string text;

  size_t end() const { return position + length; }
  bool overlaps(const Hit& other) const { return position < other.end() && other.position < end(); }
};

// The lines one edit wrote, by their numbers after the call. An edit that only removed lines has a count of 0 and the number of the line
// that now follows the cut.
struct Written {
  size_t start;
  size_t count;
};

// Why a call's edits were refused, and the header of each edit that was, once for each time it was.
struct Refusals {
  std::vector<std::string> errors;
  std::vector<size_t> headers;
};

// Every place on the line that holds a swap's old text, left to right.
[[nodiscard]] std::vector<Hit> swapHits(const SwapText& swap, std::string_view line);

// Puts % edits on the files their find matched and gathers each file's edits into one entry. earlier holds the key's find from before this call,
// which % with no find before it in the spec stands for; it is null without a key.
[[nodiscard]] bool expandFound(
  const std::vector<FileEdits>& entries, const FoundByQuery& found, const LastFind* earlier, std::vector<FileEdits>& files, std::string& error);

// Checks every numbered edit against the file and sorts the edits by line, *~ first.
void validate(FileEdits& file, const Document& document, const Record& record, const Seen* earlier, Refusals& refusals);

// Rebuilds the document's lines and its record in memory, fills written in file order, and returns the report. Only a *~ can still be refused here.
std::string apply(const FileEdits& file, Document& document, Record& record, std::vector<Written>& written, Refusals& refusals);

// Prints the lines around each edit of one file as they now are and marks those it printed whole as read and placed in the record.
// Each printed line comes off budget, which one call shares across its files. Returns how many edits it could not show.
size_t printSeams(const Document& document, Record& record, std::span<const Written> written, size_t& budget, std::ostream& output);

}
