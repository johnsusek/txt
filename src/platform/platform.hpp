#pragma once

#include <string>

namespace txt {

// Gives the copy the original's extended attributes and ACL. A volume that keeps no attributes has none to give, which is no failure.
[[nodiscard]] bool copyMetadata(const std::string& original, const std::string& copy);

// Renames to a path only while nothing is there, failing with EEXIST otherwise, and with ENOTSUP on a volume that has no such rename.
[[nodiscard]] bool renameExclusive(const std::string& from, const std::string& to);

// Deletes a temporary file, even one whose copied ACL forbids that.
void removeTemporary(const std::string& path);

// Lifts the limit on open files as far as the system lets this process, since a call holds one open folder for each folder it edits in.
void raiseFileLimit();

}
