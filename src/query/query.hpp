#pragma once

#include "spec/spec.hpp"

#include <string>
#include <vector>

// The lines a find matched in one file, all of them, printed or not.
struct Found {
  std::string path;
  std::vector<size_t> lines;
};

// Expands a find's place into the files it names, sorted.
bool expandPlace(const std::string& place, std::vector<std::string>& files, std::string& error);

// Runs a spec's reads and finds in order, printing what they show and recording it under the key's directory.
// found[index] holds what the query at that index matched. Returns false if any of them failed; the rest still run.
bool runQueries(const std::vector<Query>& queries, const std::string& directory, std::vector<std::vector<Found>>& found);
