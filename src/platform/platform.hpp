#pragma once

#include <string>

// Gives the copy the original's extended attributes and ACL.
bool copyMetadata(const std::string& original, const std::string& copy);

// Renames over the destination, or with exclusive only while nothing is there, failing with EEXIST otherwise.
bool renameOver(const std::string& from, const std::string& to, bool exclusive);

// Deletes a temporary file, even one whose copied ACL forbids that.
void removeTemporary(const std::string& path);

// Lifts the limit on open files as far as the system lets this process, since a call holds one open folder for each folder it edits in.
void raiseFileLimit();
