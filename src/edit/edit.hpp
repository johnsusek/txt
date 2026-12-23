#pragma once

#include "document/document.hpp"
#include "query/query.hpp"
#include "seen/seen.hpp"
#include "spec/spec.hpp"

#include <cstdint>

struct Swapped {
  std::string line;
  size_t count = 0;
  bool empty = false;
};

// The line with every match of a swap's old text replaced, and how many there were.
Swapped swapLine(const Edit& edit, const std::string& line);

// Puts % edits on the files their find matched and gathers each file's edits into one entry. earlier holds the key's find from before this call,
// which % with no find before it in the spec stands for; it is null without a key.
bool expandFound(const std::vector<FileEdits>& entries, const std::vector<std::vector<Found>>& found, const Held* earlier, std::vector<FileEdits>& files, std::string& error);

// Checks every numbered edit against the file and sorts the edits by line, *~ first.
void validate(FileEdits& file, const Document& document, const Record& record, std::vector<std::string>& errors);

// Rebuilds the document's lines and its record in memory, and returns the report.
std::string apply(const FileEdits& file, Document& document, Record& record, std::vector<std::string>& errors);
