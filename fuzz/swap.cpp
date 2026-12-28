// Runs a swap through runSpec on a random file and checks the file it leaves against a model of swap written apart from src/.
// A swap the model refuses has to leave the file byte for byte, one it takes has to leave the model's text, and swapping back restores the file.
#include "run/run.hpp"
#include "harness.hpp"

#include <fuzzer/FuzzedDataProvider.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <unistd.h>

namespace txt {

// The file every run edits, alone in a folder of its own, by its full path, since libFuzzer reads the corpus by paths relative to where it started.
static std::string folder;
static std::string name;
static const std::string mark = "\xEF\xBB\xBF";
static const size_t none = std::string::npos;

struct Shape {
  bool bom = false;
  bool crlf = false;
  bool final = true;
  std::vector<std::string> lines;
};

static std::vector<std::string> split(const std::string& text) {
  std::vector<std::string> parts;

  for (size_t from = 0;;) {
    size_t at = text.find('\n', from);
    parts.push_back(text.substr(from, at == none ? none : at - from));

    if (at == none) return parts;

    from = at + 1;
  }
}

static std::string join(const std::vector<std::string>& lines, const std::string& ending) {
  std::string text;

  for (size_t index = 0; index < lines.size(); index++) {
    text += (index > 0 ? ending : "") + lines[index];
  }

  return text;
}

static bool blank(const std::string& text) { return text.find_first_not_of(" \t\r") == none; }

// A file is CRLF when it has a line break and every one is \r\n; otherwise a \r stays part of its line.
static Shape shapeOf(std::string body) {
  Shape shape;
  shape.bom = body.starts_with(mark);

  if (shape.bom) body.erase(0, mark.size());

  if (body.empty()) return shape;

  size_t breaks = std::count(body.begin(), body.end(), '\n');
  size_t pairs = 0;

  for (size_t at = body.find("\r\n"); at != none; at = body.find("\r\n", at + 2)) {
    pairs++;
  }

  shape.crlf = breaks > 0 && breaks == pairs;
  shape.final = body.back() == '\n';
  std::string logical;

  for (size_t index = 0; index < body.size(); index++) {
    if (shape.crlf && body[index] == '\r' && index + 1 < body.size() && body[index + 1] == '\n') continue;

    logical += body[index];
  }

  if (shape.final) logical.pop_back();

  shape.lines = split(logical);
  return shape;
}

static std::string render(const Shape& shape) {
  std::string ending = shape.crlf ? "\r\n" : "\n";
  std::string text = (shape.bom ? mark : "") + join(shape.lines, ending);
  return text + (shape.final && !shape.lines.empty() ? ending : "");
}

// What txt should leave after swapping old for replacement, or nothing if it should refuse because old is not in the file exactly once.
// With no replacement the lines go, unless text is left around the match.
static std::optional<std::string> model(const std::string& text, const std::string& old, const std::string& replacement) {
  Shape shape = shapeOf(text);
  std::string joined = join(shape.lines, "\n");
  size_t at = joined.find(old);

  if (at == none || joined.find(old, at + 1) != none) return std::nullopt;

  size_t end = at + old.size();
  size_t index = std::count(joined.begin(), joined.begin() + at, '\n');
  size_t last = index + std::count(old.begin(), old.end(), '\n');
  size_t lineStart = at == 0 ? 0 : joined.rfind('\n', at - 1) + 1;
  size_t lineEnd = std::min(joined.find('\n', end), joined.size());
  std::string before = joined.substr(lineStart, at - lineStart);
  std::string after = joined.substr(end, lineEnd - end);
  std::vector<std::string> body = replacement.empty() ? std::vector<std::string>() : split(replacement);

  if (body.empty() && !blank(before + after)) body.push_back(before + after);

  if (!replacement.empty()) {
    body.front() = before + body.front();
    body.back() += after;
  }

  bool lastTaken = last + 1 == shape.lines.size();
  std::vector<std::string> lines(shape.lines.begin(), shape.lines.begin() + index);
  lines.insert(lines.end(), body.begin(), body.end());
  lines.insert(lines.end(), shape.lines.begin() + last + 1, shape.lines.end());

  // The missing final line break went with the last line, so the line that ends the file now had one. An empty last line needs one.
  if (body.empty() && lastTaken && index > 0) shape.final = true;

  if (!lines.empty() && lines.back().empty()) shape.final = true;

  shape.lines = lines;
  return render(shape);
}

// A spec drops a \r at the end of each of its lines, and a swap needs its first and last lines to hold more than whitespace.
static bool expressible(const std::string& text, bool searched) {
  std::vector<std::string> lines = split(text);

  if (std::any_of(lines.begin(), lines.end(), [](const std::string& line) { return line.ends_with('\r'); })) return false;

  return !searched || (!blank(lines.front()) && !blank(lines.back()));
}

// One backslash goes in front of a line that starts with @@ after any run of them.
static std::string escaped(const std::string& text) {
  std::vector<std::string> lines = split(text);

  for (std::string& line : lines) {
    size_t marker = line.find_first_not_of('\\');

    if (marker != none && line.compare(marker, 2, "@@") == 0) line.insert(0, "\\");
  }

  return join(lines, "\n");
}

// Writes text to the file, runs the swap, checks what it left against the model, and returns that.
static std::string check(const std::string& text, const std::string& old, const std::string& replacement) {
  std::ofstream(name, std::ios::binary | std::ios::trunc) << text;
  std::string spec = "@@ " + name + " swap\n" + escaped(old) + (replacement.empty() ? "" : "\n@@ with\n" + escaped(replacement));
  Keys keys;
  std::ostringstream output;
  bool took = runSpec(spec, "", keys, output);
  std::ostringstream written;
  written << std::ifstream(name, std::ios::binary).rdbuf();
  std::string now = written.str();
  std::optional<std::string> expected = model(text, old, replacement);

  std::string wanted = expected ? shown(*expected) : "refused";

  auto fail = [&](const std::string& why) {
    report(why, {{"file", shown(text)}, {"spec", shown(spec)}, {"reply", shown(output.str())}, {"after", shown(now)}, {"model", wanted}});
  };

  size_t entries = std::distance(std::filesystem::directory_iterator(folder), std::filesystem::directory_iterator());

  if (entries != 1) fail("the call left other files beside the one it edited");

  if (!took && now != text) fail("a refused call changed the file");

  if (took && !expected) fail("took a swap the model refuses");

  if (!took && expected) fail("refused a swap the model takes");

  if (took && now != *expected) fail("wrote other text than the model");

  return now;
}

extern "C" int LLVMFuzzerInitialize(int*, char***) {
  folder = (std::filesystem::temp_directory_path() / "txt-fuzz-XXXXXX").string();

  if (!mkdtemp(folder.data())) report("cannot make a folder to work in", {{"folder", folder}});

  name = std::filesystem::canonical(folder).string() + "/file.txt";
  std::atexit([] { std::filesystem::remove_all(folder); });
  return 0;
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
  FuzzedDataProvider data(bytes, size);
  uint8_t flags = data.ConsumeIntegral<uint8_t>();
  size_t start = data.ConsumeIntegral<uint16_t>();
  size_t length = data.ConsumeIntegral<uint16_t>();
  std::string text = data.ConsumeRandomLengthString(2048);
  std::string replacement = data.ConsumeRandomLengthString(256);

  if (flags & 1) {
    std::vector<std::string> lines = split(text);
    text = join(lines, "\r\n");
  }

  if (flags & 2) text = mark + text;

  // Most swaps take text from the file, so they are found once or more; the rest take bytes of their own, which are mostly missing.
  std::string joined = join(shapeOf(text).lines, "\n");
  std::string old = data.ConsumeRemainingBytesAsString();

  if (!(flags & 4) && !joined.empty()) {
    start %= joined.size();
    old = joined.substr(start, 1 + length % (joined.size() - start));
  }

  if (old.empty() || !sendable(old) || !sendable(replacement) || !expressible(old, true) || !expressible(replacement, false)) return 0;

  std::string after = check(text, old, replacement);

  if (!model(text, old, replacement) || replacement.empty() || !expressible(replacement, true)) return 0;

  // An edit that leaves every line break \r\n, or none of them, settles which the file has, so swapping back writes the other kind.
  if (shapeOf(after).crlf != shapeOf(text).crlf || !model(after, replacement, old)) return 0;

  std::string back = check(after, replacement, old);

  if (back == text) return 0;

  std::string swapped = shown(old) + " for " + shown(replacement);
  report("swapping back did not restore the file", {{"file", shown(text)}, {"swap", swapped}, {"after", shown(after)}, {"back", shown(back)}});
}

}
