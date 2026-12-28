#include "spec/spec.hpp"

#include <algorithm>
#include <filesystem>
#include <istream>

namespace txt {

// clang-format off
const char* instructions = R"(txt reads, searches and edits text files through one tool. Use it where you would otherwise write a sed, perl, awk or Python script, or make several edit calls in a row: one txt call holds any number of edits in any number of files, and nothing is written unless every one of them fits. To replace text you can quote, send `@@ PATH swap`, the old lines, `@@ with` and the new lines; that takes no read and no line numbers first. To see what a long file holds before reading part of it, send `@@ read PATH outline`.)";

const char* usage = R"(Reads, searches and edits text files. `spec` holds one or more headers, each on a line that starts with @@, and under each header the lines it takes. One call takes any number of headers, for any number of files.

Pick the header by the job:
  Replace or delete text you can quote, wherever in its lines it starts and stops: @@ PATH swap, the text, then @@ with and the new text. Send it with no read or find first.
  Add lines at the end or the top of a file: @@ PATH $+ or @@ PATH 0+. No read first.
  Change the same text in many files: @@ find PLACE with the text under it, then @@ % *~ with the old text and the new text under it, in the same call or the next.
  Change lines a read or find printed: @@ PATH N-M, N or N+, by their numbers.
  Find a file by its name: @@ find **/NAME, with no text line.
  See what a long file holds before reading part of it: @@ read PATH outline.

One call with four edits in two files. An edit header with no PATH, here @@ swap, keeps the file of the header before. The second swap's text stops part way through its line, `func main() {`, and the rest of that line stays. The third has no @@ with, so its line is deleted:

@@ src/point.swift swap
  var x = 0
  var y = 0
@@ with
  var x = 0.0
  var y = 0.0
@@ swap
func main(
@@ with
/// Prints the origin.
func main(
@@ swap
func origin() -> Point { Point() }
@@ src/use.swift $+
func origin() -> Point { Point() }

A spec stops at the last character of its last line, as that one does after `Point() }`. Put no line break there: one adds a blank line to its last edit or swap.
A call makes every one of its edits or none, and a reply that is not an error means they were made as written, so do not read or find afterwards to check.

Every header:
  @@ read PATH [N-M]...  print the file's lines with their numbers, or only lines N to M (N- to the end)
  @@ read PATH [N-M] outline  print only the lines that open an indented block, or a Markdown file's headings
  @@ find PLACE [+N|+block]  print each line that holds the text on the next line, with its number; +N adds the N lines before and after each, and +block the indented block around each
  @@ write PATH  make the file hold the lines that follow
  @@ PATH swap  find the lines that follow, which sit in the file as one block exactly once,
  @@ with  and put the lines under this header in their place; without it they are deleted
  @@ ...  between a swap's lines: the file lines from the ones above it to the nearest place the ones below it fit
  @@ PATH N-M [FIRST ... LAST]  replace lines N to M with the lines that follow, or delete them if none do
  @@ PATH N [FIRST]  replace line N
  @@ PATH N+ [FIRST]  insert the lines that follow after line N, which stays
  @@ PATH 0+, @@ PATH $+  insert them at the top or the end of the file, read or not
  @@ PATH N~  on line N, swap the text on the next line for the text on the line after it, with no @@ with between the two
  @@ PATH *~  the same swap wherever the text is in the file
  @@ % *~, @@ % :~, @@ % 0+, @@ % $+  *~, 0+ or $+ in every file, or N~ on every line, that the find before it matched
  @@ again  first in a spec after a refused call: run the edits it held, with the headers that follow

A PLACE is a file, a folder or a pattern with *, **, ?, [] and {a,b}. A PATH is relative to the folder the server was started in and takes spaces as they are.
FIRST and LAST are optional guards, how lines N and M start, written with ... between them. An edit whose guard does not match is refused.
A / after find or ~ (find/, N~/, *~/, :~/) reads the text as an ECMAScript regex with the u flag, matching within one line. In the new text $1 is its first group and $$ a dollar sign.
A text line that starts with @@ is written \@@.
Reads and finds see the files as they were before the call, and edits come after them. The lines a reply prints count as read, so an edit by number needs no read after it.)";
// clang-format on

std::string trimmed(const std::string& text) {
  size_t first = text.find_first_not_of(" \t\r");

  if (first == std::string::npos) return "";

  return text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
}

// Whether trimmed would leave nothing, without making the trimmed copy.
bool blank(std::string_view text) { return text.find_first_not_of(" \t\r") == std::string_view::npos; }

static bool parseLines(const std::string& token, Range& range) {
  size_t dash = token.find('-');
  std::string first = token.substr(0, dash);
  std::string last = dash == std::string::npos ? first : token.substr(dash + 1);

  // N- runs to the end of the file, which the read clamps to its last line.
  bool open = dash != std::string::npos && last.empty();

  if (open) last = "999999999";

  if (first.empty() || last.empty() || first.size() > 9 || last.size() > 9) return false;

  if (first.find_first_not_of("0123456789") != std::string::npos || last.find_first_not_of("0123456789") != std::string::npos) return false;

  range = {std::stoul(first), std::stoul(last)};
  return range.first > 0 && range.second >= range.first;
}

// A swap's regex may not match empty text, which it would put its new text beside on every line; a find's may, since it replaces nothing.
static bool compile(const std::string& text, bool swaps, Regex& pattern, std::string& error) {
  if (!compileRegex(text, pattern, error)) {
    // u mode refuses some text older engines read as literal, so the refusal names the usual cause.
    bool syntax = error == "syntax error" || error == "invalid repetition count";

    if (syntax && text.find_first_of("{}]") != std::string::npos) error += "; with the u flag a literal {, } or ] is written \\{, \\} or \\]";

    if (error.starts_with("back reference out of range")) error += "; a character by its code is written \\x61";

    if (error == "expecting ':'") error += "; a flag goes on a group, as (?i:abc)";

    error = "has a bad regex: " + error;
    return false;
  }

  if (swaps && regexSearch(pattern, "")) error = "regex matches empty text";

  return error.empty();
}

// Reads N, N-M, N+, N~, *~ or :~, the last three with / for a regex. An insertion removes nothing, so its end sits one line before its start.
static bool parseRange(std::string token, Edit& edit) {
  edit.label = token;
  bool regex = token.size() > 2 && token.ends_with("~/");

  if (regex) token.pop_back();

  if (token == "*~") edit.kind = SwapAll{{regex}};

  if (token == ":~") edit.kind = SwapFound{{regex}};

  if (token == "swap") edit.kind = SwapBlock();

  if (token == "$+") edit.kind = Append();

  // The edit is still the Replace it began as unless the token was one of those, and every other token starts with a line number.
  if (!std::holds_alternative<Replace>(edit.kind)) return true;

  size_t digits = token.find_first_not_of("0123456789");

  if (token.empty() || token.size() > 18 || digits == 0) return false;

  size_t first = std::stoul(token.substr(0, digits));
  edit.start = first;
  edit.end = first;

  if (digits == std::string::npos) return first > 0;

  std::string rest = token.substr(digits);

  if (rest == "+") {
    edit.kind = Insert();
    edit.start = first + 1;
    return true;
  }

  if (rest == "~") {
    edit.kind = SwapLine{{regex}};
    return first > 0;
  }

  if (rest[0] != '-' || rest.size() < 2 || rest.find_first_not_of("0123456789", 1) != std::string::npos) return false;

  edit.end = std::stoul(rest.substr(1));
  return first > 0 && edit.end >= first;
}

// The texts of a swap within a line, or null for any other edit.
static SwapText* swapText(Kind& kind) {
  if (SwapLine* line = std::get_if<SwapLine>(&kind)) return line;

  if (SwapAll* all = std::get_if<SwapAll>(&kind)) return all;

  return std::get_if<SwapFound>(&kind);
}

static bool exists(const std::string& path) {
  std::error_code failure;
  return path == "%" || std::filesystem::exists(path, failure);
}

// An edit header is "[PATH] RANGE [FIRST [... LAST]]". Without PATH it keeps the file of the header before. A PATH can hold a word
// that reads as a range, as "Season 1 recap.txt 2" does, so of the words that do, the one after the longest PATH that exists is the range.
static bool parseEdit(const std::string& header, std::string& path, Edit& edit, std::string& error) {
  size_t position = std::string::npos;
  size_t stop = 0;

  for (size_t start = 0; start < header.size();) {
    size_t space = header.find(' ', start);
    size_t end = space == std::string::npos ? header.size() : space;
    Edit parsed;

    // "swap" is the header's last word, so a file of that name can still be edited by line number.
    bool range = parseRange(header.substr(start, end - start), parsed) && (!std::holds_alternative<SwapBlock>(parsed.kind) || end == header.size());

    if (range && (position == std::string::npos || exists(trimmed(header.substr(0, start))))) {
      position = start;
      stop = end;
      edit = parsed;
    }

    start = end + 1;
  }

  if (position == std::string::npos) {
    error = "no line range, and a text line that starts with @@ is written \\@@";
    return false;
  }

  if (position > 0) path = trimmed(header.substr(0, position));

  std::string padded = " " + header.substr(stop) + " ";
  size_t separator = padded.find(" ... ");
  bool guarded = !blank(padded);
  bool hasLastGuard = separator != std::string::npos;
  Replace* replace = std::get_if<Replace>(&edit.kind);
  Insert* insert = std::get_if<Insert>(&edit.kind);
  bool multiline = replace && edit.end > edit.start;
  bool found = path == "%";
  bool swapsFound = std::holds_alternative<SwapFound>(edit.kind);
  bool appends = std::holds_alternative<Append>(edit.kind);
  bool prepends = insert && edit.end == 0;
  bool everyFile = swapsFound || appends || prepends || std::holds_alternative<SwapAll>(edit.kind);

  if (path.empty()) {
    error = "no file named yet";
  } else if (found && !everyFile) {
    error = "% takes *~, :~, 0+ or $+";
  } else if (!found && swapsFound) {
    error = ":~ takes % for its file";
  } else if (guarded && (appends || swapText(edit.kind))) {
    error = edit.label + " takes no guard";
  } else if (multiline && guarded && !hasLastGuard) {
    error = edit.label + " takes its guards as FIRST ... LAST, with the three dots between them, or takes none";
  } else if (!multiline && hasLastGuard) {
    error = edit.label + " takes one guard";
  } else if (prepends && guarded) {
    error = "0+ takes no guard";
  }

  if (guarded && insert) insert->guard = trimmed(padded);

  if (guarded && replace) replace->firstGuard = trimmed(padded.substr(0, separator));

  if (hasLastGuard && replace) replace->lastGuard = trimmed(padded.substr(separator + 5));

  return error.empty();
}

// A read header is "PATH [N-M]... [outline]". The word and the ranges come off its end, so the path before them can hold spaces,
// and a file named outline can still be read, since a header that holds nothing else names the file. A path can end in a word
// that reads as a range, as "part 2" does, so the ranges stop at the longest path that exists.
static bool parseRead(std::string rest, Read& read, std::string& error) {
  Range range;

  if (rest.ends_with(" outline")) {
    read.outline = true;
    rest = trimmed(rest.substr(0, rest.size() - 8));
  }

  for (size_t space = rest.rfind(' '); !exists(rest) && space != std::string::npos && parseLines(rest.substr(space + 1), range); space = rest.rfind(' ')) {
    read.ranges.insert(read.ranges.begin(), range);
    rest = trimmed(rest.substr(0, space));
  }

  read.path = rest;

  if (rest.empty()) error = "read needs a file";

  return error.empty();
}

// Takes a swap's old text, and its new text if it has one, off the lines under its header. Any other count of lines leaves old empty, which checkEdits refuses.
static void readSwap(std::vector<std::string>& body, SwapText& swap) {
  while (body.size() > 2 && body.back().empty()) {
    body.pop_back();
  }

  if (body.empty() || body.size() > 2) return;

  swap.old = std::move(body[0]);

  if (body.size() == 2) swap.replacement = std::move(body[1]);
}

// A plain find with no text becomes a listing of its place's files. Blank lines come off its end, but a lone line of spaces or tabs is its text.
static bool checkFind(Query& query, std::vector<std::string>& body, std::string& error) {
  Find& find = std::get<Find>(query);

  while (!body.empty() && (body.back().empty() || (body.size() > 1 && blank(body.back())))) {
    body.pop_back();
  }

  if (body.empty() && !find.regex) {
    if (find.context > 0 || find.block) {
      error = std::string("find with ") + (find.block ? "+block" : "+N") + " takes its text on the line after it";
      return false;
    }

    query = Listing{std::move(find.place)};
    return true;
  }

  if (body.size() != 1) {
    error = "find takes its text on the one line after it";
    return false;
  }

  find.text = body[0];

  if (find.regex && !compile(find.text, false, find.pattern, error)) error = "find " + error;

  return error.empty();
}

// A find header is "PLACE [+N]", where N is how many lines to print around each match, or "PLACE +block" to print the block around each.
static bool parseFind(std::string rest, Find& find, std::string& error) {
  size_t space = rest.rfind(' ');
  std::string last = rest.substr(space == std::string::npos ? 0 : space + 1);

  if (space != std::string::npos && last.size() > 1 && last.size() < 5 && last[0] == '+' && last.find_first_not_of("0123456789", 1) == std::string::npos) {
    find.context = std::stoul(last.substr(1));
    rest = trimmed(rest.substr(0, space));
  }

  if (space != std::string::npos && last == "+block") {
    find.block = true;
    rest = trimmed(rest.substr(0, space));
  }

  find.place = rest;

  if (rest.empty()) error = "find needs a place to look";

  return error.empty();
}

enum class Target { none, read, find, edit, write, with };

// Where a spec's reading stands: the last header's target, the lines gathered under it, and the path an edit header without one keeps.
// current is the entry in spec.files that the last edit or write header went to, and lastFind the number of the last find, from 1, or 0.
struct Parser {
  Spec& spec;
  std::string& error;
  Target target = Target::none;
  std::string path = {};
  std::vector<std::string> body = {};
  bool swapOpen = false;
  size_t headers = 0;
  size_t edits = 0;
  size_t lastFind = 0;
  size_t current = 0;
};

static bool fail(Parser& parser, const std::string& message) {
  parser.error = message;
  return false;
}

static bool addText(Parser& parser, const std::string& line) {
  if (line.starts_with("@@")) return fail(parser, "a header needs a space after its @@, and a text line that starts with @@ is written \\@@");

  // One backslash comes off any run of them in front of @@, so a text line can itself start with \@@.
  size_t marker = line.find_first_not_of('\\');
  bool escaped = marker != std::string::npos && marker > 0 && line.compare(marker, 2, "@@") == 0;
  parser.body.push_back(escaped ? line.substr(1) : line);
  return true;
}

// @@ ... is no header: the swap above it reads on into the same lines.
static bool markGap(Parser& parser) {
  if (parser.target != Target::edit || !parser.swapOpen) return fail(parser, "@@ ... goes between the lines of a swap");

  SwapBlock& swap = std::get<SwapBlock>(parser.spec.files[parser.current].edits.back().kind);

  if (swap.gap > 0) return fail(parser, "swap takes one @@ ...");

  if (parser.body.empty()) return fail(parser, "swap needs a line above its @@ ... and one below it");

  swap.gap = parser.body.size();
  return true;
}

// Hands the lines gathered since the last header to what that header made. last says the spec ends here.
static bool finishHeader(Parser& parser, bool last) {
  std::vector<std::string> body = std::move(parser.body);
  parser.body.clear();

  if (parser.target == Target::find) return checkFind(parser.spec.queries.back(), body, parser.error);

  if (parser.target == Target::none || parser.target == Target::read) {
    bool stray = std::ranges::any_of(body, [](const std::string& text) { return !blank(text); });
    return !stray || fail(parser, "text after a header that takes none");
  }

  FileEdits& file = parser.spec.files[parser.current];

  if (parser.target == Target::write) {
    // A file's last line break is not a blank line, so a write drops the one after the spec's final line break.
    if (last && !body.empty() && body.back().empty()) body.pop_back();

    file.body = std::move(body);
    return true;
  }

  Edit& edit = file.edits.back();
  SwapBlock* block = std::get_if<SwapBlock>(&edit.kind);

  if (block && parser.target == Target::edit) {
    // Only a final line break can leave an empty last line, since getline drops the line break of every line before it.
    block->finalBlank = last && body.size() > 1 && body.back().empty();
    block->wanted = std::move(body);
    return true;
  }

  if (SwapText* swap = swapText(edit.kind)) {
    readSwap(body, *swap);
    return true;
  }

  edit.body = std::move(body);
  return true;
}

// The edits for a path go to one entry, and so do % edits after one find.
static FileEdits& fileEntry(Parser& parser, const std::string& name) {
  std::vector<FileEdits>& files = parser.spec.files;
  size_t find = name == "%" ? parser.lastFind : 0;
  auto file = std::ranges::find_if(files, [&](const FileEdits& other) { return other.path == name && other.find == find; });
  parser.current = file - files.begin();

  if (file == files.end()) files.push_back({.path = name, .find = find, .remembered = name == "%" && find == 0});

  return files[parser.current];
}

static bool startRead(Parser& parser, const std::string& rest) {
  parser.target = Target::read;
  Read& read = parser.spec.queries.emplace_back().emplace<Read>();

  if (!parseRead(rest, read, parser.error)) return false;

  parser.path = read.path;
  return true;
}

static bool startFind(Parser& parser, const std::string& rest, bool regex) {
  parser.target = Target::find;
  Find& find = parser.spec.queries.emplace_back().emplace<Find>();
  find.regex = regex;

  // A place is no one file, so an edit header after a find has to name its own, or %.
  parser.lastFind = parser.spec.queries.size();
  parser.path.clear();
  return parseFind(rest, find, parser.error);
}

static bool startWrite(Parser& parser, const std::string& rest) {
  parser.target = Target::write;

  if (rest.empty() || rest == "%") return fail(parser, "write needs a file");

  FileEdits& file = fileEntry(parser, rest);

  if (file.write) return fail(parser, rest + " is written twice");

  parser.path = rest;
  file.write = true;
  file.header = ++parser.edits;
  return true;
}

static bool startEdit(Parser& parser, const std::string& header) {
  parser.target = Target::edit;
  Edit edit;

  if (!parseEdit(header, parser.path, edit, parser.error)) return false;

  edit.header = ++parser.edits;
  parser.swapOpen = std::holds_alternative<SwapBlock>(edit.kind);
  fileEntry(parser, parser.path).edits.push_back(std::move(edit));
  return true;
}

static bool startHeader(Parser& parser, const std::string& header) {
  std::string verb = header.substr(0, header.find(' '));
  std::string rest = verb.size() < header.size() ? trimmed(header.substr(verb.size())) : "";
  bool afterSwap = parser.swapOpen;
  parser.swapOpen = false;
  parser.headers++;

  if (verb == "again" && rest.empty()) {
    if (parser.headers > 1) return fail(parser, "again goes first in its spec");

    parser.target = Target::none;
    parser.spec.again = true;
    return true;
  }

  if (verb == "with" && rest.empty()) {
    if (!afterSwap) return fail(parser, "with follows a swap header and its lines");

    parser.target = Target::with;
    return true;
  }

  if (verb == "read") return startRead(parser, rest);

  if (verb == "find" || verb == "find/") return startFind(parser, rest, verb == "find/");

  if (verb == "write") return startWrite(parser, rest);

  return startEdit(parser, header);
}

// Checks what only the whole spec can show: that each edit got the lines it needs, and that no file is both written and edited.
static bool checkEdits(Spec& spec, std::string& error) {
  for (FileEdits& file : spec.files) {
    if (file.write && !file.edits.empty()) {
      error = file.path + " is both written and edited";
      return false;
    }

    for (Edit& edit : file.edits) {
      const SwapBlock* block = std::get_if<SwapBlock>(&edit.kind);
      SwapText* swap = swapText(edit.kind);

      if (block && block->wanted.empty()) {
        error = file.path + ": swap takes the lines to find under it, then @@ with and the lines to put in their place";
        return false;
      }

      if (block && block->gap > 0 && block->wanted.size() <= block->gap + (block->finalBlank ? 1 : 0)) {
        error = file.path + ": swap needs a line above its @@ ... and one below it";
        return false;
      }

      if (swap && swap->old.empty()) {
        error = file.path + ": " + edit.label + " takes the old text on one line and the new text on the next";
        return false;
      }

      if (swap && swap->regex && !compile(swap->old, true, swap->pattern, error)) {
        error.insert(0, file.path + ": " + edit.label + " ");
        return false;
      }
    }
  }

  if (spec.queries.empty() && spec.files.empty() && !spec.again) error = "nothing to do";

  return error.empty();
}

bool readSpec(std::istream& input, Spec& spec, std::string& error) {
  Parser parser{spec, error};
  std::string line;
  size_t number = 0;
  size_t headerLine = 0;

  auto failAt = [&](size_t place) {
    error = "spec line " + std::to_string(place) + ": " + error;
    return false;
  };

  // A line break at the very end leaves one more line, a blank one, so the loop goes on until getline has hit the end of the input.
  while (!input.eof()) {
    std::getline(input, line);
    number++;

    // A spec sent with CRLF line breaks is read as if sent with LF, so no \r reaches a file or a swap's text.
    if (line.ends_with('\r')) line.pop_back();

    if (!line.starts_with("@@ ")) {
      if (!addText(parser, line)) return failAt(number);

      continue;
    }

    std::string header = trimmed(line.substr(3));

    if (header == "...") {
      if (!markGap(parser)) return failAt(number);

      continue;
    }

    if (!finishHeader(parser, false)) return failAt(headerLine);

    headerLine = number;

    if (!startHeader(parser, header)) return failAt(number);
  }

  if (!finishHeader(parser, true)) return failAt(headerLine);

  return checkEdits(spec, error);
}

}
