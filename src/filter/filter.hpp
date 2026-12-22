#pragma once

#include <iosfwd>
#include <string>

// Runs a filter program such as "keep /error/; head 40" over the lines read from input and prints what is left.
bool runFilter(const std::string& program, std::istream& input, std::string& error);
