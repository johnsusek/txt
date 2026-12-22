#pragma once

#include <string>
#include <vector>

struct Document {
  std::string name;
  std::string path;
  std::string original;
  std::vector<std::string> lines;
  bool finalNewline = true;
  bool carriageReturns = false;
  bool created = false;
};

// Fills the document from the file a path leads to, symbolic links followed.
bool load(const std::string& name, Document& document);

// Makes an empty document for a file that does not exist yet, whose folders are made when it is written. False if something is at the path.
bool create(const std::string& name, Document& document);

// Writes every document or none. Returns what went wrong, or nothing.
std::string commit(const std::vector<Document>& documents);
