#include "spec/spec.hpp"

#include <algorithm>
#include <filesystem>
#include <sstream>

const char* instructions = R"(txt reads, searches and edits text files through one tool. Use it where you would otherwise write a sed, perl, awk or Python script, or make several edit calls in a row: one txt call holds any number of edits in any number of files, and nothing is written unless every one of them fits. To replace text you can quote, send `@@ PATH swap`, the old lines, `@@ with` and the new lines; that takes no read and no line numbers first. To see what a long file holds before reading part of it, send `@@ read PATH outline`.)";

const char* usage = R"(Reads, searches and edits text files. `spec` is a list of blocks. Each block is a header, a line that starts with @@, and under it the lines it takes; a swap's @@ with and its lines go in the swap's block. One call takes any number of blocks, for any number of files.

Pick the header by the job:
  Replace or delete text you can quote, wherever in its lines it starts and stops: @@ PATH swap, the text, then @@ with and the new text. Send it with no read or find first.
  Add lines at the end or the top of a file: @@ PATH $+ or @@ PATH 0+. No read first.
  Change the same text in many files: @@ find PLACE with the text, then @@ % *~ with the old and the new text, in the same call or the next.
  Change lines a read or find printed: @@ PATH N-M, N or N+, by their numbers.
  Find a file by its name: @@ find **/NAME, with no text line.
  See what a long file holds before reading part of it: @@ read PATH outline.

One call with four edits in two files, as four blocks. A swap with no PATH keeps the file of the header before. The second swap's text stops part way through its line, `func main() {`, and the rest of that line stays. The third has no @@ with, so its line is deleted:

[
  "@@ src/point.swift swap\n  var x = 0\n  var y = 0\n@@ with\n  var x = 0.0\n  var y = 0.0",
  "@@ swap\nfunc main(\n@@ with\n/// Prints the origin.\nfunc main(",
  "@@ swap\nfunc origin() -> Point { Point() }",
  "@@ src/use.swift $+\nfunc origin() -> Point { Point() }"
]

A block stops at the last character of its last line, as each one here does. Put no line break there: a line break at the end of a block adds one more line, a blank one, to its last edit or swap.
A call makes every one of its edits or none, and a reply that is not an error means they were made as written, so do not read or find afterwards to check.

Every header:
  @@ read PATH [N-M]...        print the file's lines with their numbers, or only lines N to M (N- to the end), then "COUNT lines" if the last line went unprinted
  @@ read PATH [N-M] outline   print only the lines that open an indented block, at the two shallowest indentations among them, or a Markdown file's headings at its two shallowest levels
  @@ find PLACE [+N]           print each line that holds the text on the next line, numbered, under "== PATH" for its file; +N adds the N lines before and after each, and +block in its place prints the indented block around each, up to 40 lines, so an edit by number can follow with no read. With no text line, list the files in PLACE.
  @@ find/ PLACE [+N]          find with the text read as a regex
  @@ write PATH                make the file hold the lines that follow
  @@ PATH swap                 find the lines that follow, which sit in the file as one block exactly once,
  @@ with                      and put the lines under this header in their place; without it they are deleted
  @@ ...                       between a swap's lines: the file lines from the ones above it to the nearest place the ones below it fit
  @@ PATH N-M [FIRST ... LAST] replace lines N to M with the lines that follow
  @@ PATH N [FIRST]            replace line N
  @@ PATH N+ [FIRST]           insert the lines that follow after line N, which stays and is not written again
  @@ PATH 0+                   insert them at the top of the file, read or not
  @@ PATH $+                   insert them at the end of the file, read or not
  @@ PATH N~                   on line N, swap the text on the next line for the text on the line after it, with no @@ with between the two
  @@ PATH *~                   the same swap wherever the text is in the file
  @@ % *~                      *~ in every file the find before it matched
  @@ % :~                      N~ on every line the find before it matched
  @@ % 0+, @@ % $+             0+ or $+ in every file the find before it matched or listed
  @@ swap, @@ N-M, @@ $+       any edit header with no PATH: the same file as the header before
  @@ again                     the first block after a refused call: run the edits it held, with the blocks that follow
  A / after ~ (N~/, *~/, :~/) reads the old text as a regex. % with no find before it in the spec stands for your last find, until one of its files is edited.

A read or find without `key` prints "key KEY" first. Keep that key, pass it as `key` on every later call, and never hand it to another agent, which gets its own.
N and N-M replace, and write replaces a file, only lines read, found or written under your key; for write, in an earlier call. If anything else changed the file since, the lines from that change down have to be read again.
A PLACE is a file, a folder (hidden folders and what a .gitignore names skipped, unless the PLACE names them) or a pattern with *, **, ?, [] and {a,b}. A find prints 200 lines at most, each cut at 300 characters; every line it prints whole counts as read.
An outline leaves out a line that starts with a closing bracket or with a control word such as if, for or return. It prints 200 lines at most, cut like a find's, and those it prints whole count as read; the lines between two of them are one block, to read by its numbers.
FIRST and LAST are optional guards: how line N and line M start, leading whitespace aside, with " ... " between the two, and an edit whose guard does not match is refused. In FIRST ... LAST, leave one side out for a blank line. N+ without a guard needs line N read under your key. Without guards an edit is taken only on lines that still have the numbers you last saw: after an edit adds or removes lines, the lines below it need their guards or a new read.
swap needs no line numbers and no read. Its lines have to be in the file as written, indentation included, but the first may start part way through a line and the last may stop part way through one; the rest of those two lines stays. Do not find or read first to check: a swap whose lines are not there exactly once changes nothing, and the reply says where the match broke off or where the lines are twice. Name a long block by its first and last lines with "@@ ..." between them: the lines above it have to be in the file once, and the reply says which lines it took.
N~ and :~ need their old text exactly once on the line, and *~ at least once in the file. Both cut it when no new text follows.
A regex is ECMAScript with the u flag and matches within one line; in the new text $1 is its first group, $<name> a named one, $& the match and $$ a dollar sign.
No lines after an edit header deletes the range. A text line that starts with @@ is written \@@, and one that starts with \@@ is written \\@@.
Reads and finds print in spec order and see the files as they were before the call; line numbers are those too. Edits and writes come after them, and nothing is written, in any file, unless every check passes. When some edits of a call are refused, the ones that passed are held: send a block "@@ again" and after it only the refused edits, corrected, and all of them run together.
Success prints, for each file, what *~ changed and how far lines moved ("PATH: 4 swapped, +3 from 135" means four places changed, and old line 135 and every line after it sit 3 lines further down), then the lines around each edit as they now are, with their new numbers and "..." for written lines left out. Those lines count as read, so an edit needs no read after it. A call with nothing else to print says "ok".
A relative PATH starts at the folder the server was started in. A PATH or PLACE can hold spaces, written as they are, and each header takes one.)";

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

  if (token.size() > 2 && token.compare(token.size() - 2, 2, "~/") == 0) {
    edit.regex = true;
    token.pop_back();
  }

  if (token == "*~" || token == ":~") {
    edit.kind = token == "*~" ? Kind::swapAll : Kind::swapFound;
    return true;
  }

  if (token == "swap" || token == "$+") {
    edit.kind = token == "swap" ? Kind::swapBlock : Kind::append;
    return true;
  }

  size_t digits = token.find_first_not_of("0123456789");

  if (token.empty() || token.size() > 18 || digits == 0) return false;

  size_t first = std::stoul(token.substr(0, digits));
  edit.start = first;
  edit.end = first;

  if (digits == std::string::npos) return first > 0;

  std::string rest = token.substr(digits);

  if (rest == "+") {
    edit.kind = Kind::insert;
    edit.start = first + 1;
    return true;
  }

  if (rest == "~") {
    edit.kind = Kind::swap;
    return first > 0;
  }

  if (rest[0] != '-' || rest.size() < 2 || rest.find_first_not_of("0123456789", 1) != std::string::npos) return false;

  edit.end = std::stoul(rest.substr(1));
  return first > 0 && edit.end >= first;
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
    bool range = parseRange(header.substr(start, end - start), parsed) && (parsed.kind != Kind::swapBlock || end == header.size());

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
  edit.guarded = !blank(padded);
  edit.hasLastGuard = separator != std::string::npos;
  edit.firstGuard = trimmed(padded.substr(0, separator));

  if (edit.hasLastGuard) edit.lastGuard = trimmed(padded.substr(separator + 5));

  bool unguarded = edit.kind == Kind::swap || edit.kind == Kind::swapAll || edit.kind == Kind::swapFound || edit.kind == Kind::append;
  bool multiline = edit.kind == Kind::replace && edit.end > edit.start;
  bool found = path == "%";
  bool everyFile = edit.kind == Kind::swapAll || edit.kind == Kind::swapFound || edit.kind == Kind::append || (edit.kind == Kind::insert && edit.end == 0);

  if (path.empty()) {
    error = "no file named yet";
  } else if (found && !everyFile) {
    error = "% takes *~, :~, 0+ or $+";
  } else if (!found && edit.kind == Kind::swapFound) {
    error = ":~ takes % for its file";
  } else if (unguarded && edit.guarded) {
    error = edit.label + " takes no guard";
  } else if (multiline && edit.guarded && !edit.hasLastGuard) {
    error = edit.label + " takes its guards as FIRST ... LAST, with the three dots between them, or takes none";
  } else if (!multiline && edit.hasLastGuard) {
    error = edit.label + " takes one guard";
  } else if (edit.kind == Kind::insert && edit.end == 0 && !edit.firstGuard.empty()) {
    error = "0+ takes no guard";
  }

  return error.empty();
}

// A read header is "PATH [N-M]... [outline]". The word and the ranges come off its end, so the path before them can hold spaces,
// and a file named outline can still be read, since a header that holds nothing else names the file. A path can end in a word
// that reads as a range, as "part 2" does, so the ranges stop at the longest path that exists.
static bool parseRead(std::string rest, Query& query, std::string& error) {
  Range range;

  if (rest.ends_with(" outline")) {
    query.read.outline = true;
    rest = trimmed(rest.substr(0, rest.size() - 8));
  }

  for (size_t space = rest.rfind(' '); !exists(rest) && space != std::string::npos && parseLines(rest.substr(space + 1), range); space = rest.rfind(' ')) {
    query.read.ranges.insert(query.read.ranges.begin(), range);
    rest = trimmed(rest.substr(0, space));
  }

  query.read.path = rest;

  if (rest.empty()) error = "read needs a file";

  return error.empty();
}

static bool checkSwap(const std::string& path, Edit& edit, std::string& error) {
  while (edit.body.size() > 2 && edit.body.back().empty()) {
    edit.body.pop_back();
  }

  if ((edit.body.size() != 1 && edit.body.size() != 2) || edit.body[0].empty()) {
    error = path + ": " + edit.label + " takes the old text on one line and the new text on the next";
    return false;
  }

  if (edit.regex && !compile(edit.body[0], true, edit.pattern, error)) error = path + ": " + edit.label + " " + error;

  return error.empty();
}

// A plain find with no text is a listing of its place's files. Blank lines come off its end, but a lone line of spaces or tabs is its text.
static bool checkFind(Query& query, std::vector<std::string>& body, std::string& error) {
  while (!body.empty() && (body.back().empty() || (body.size() > 1 && blank(body.back())))) {
    body.pop_back();
  }

  query.listing = body.empty() && !query.regex;

  if (query.listing && (query.context > 0 || query.block)) error = std::string("find with ") + (query.block ? "+block" : "+N") + " takes its text on the line after it";

  if (query.listing) return error.empty();

  if (body.size() != 1) {
    error = "find takes its text on the one line after it";
    return false;
  }

  query.text = body[0];

  if (query.regex && !compile(query.text, false, query.pattern, error)) error = "find " + error;

  return error.empty();
}

// A find header is "PLACE [+N]", where N is how many lines to print around each match, or "PLACE +block" to print the block around each.
static bool parseFind(std::string rest, Query& query, std::string& error) {
  size_t space = rest.rfind(' ');
  std::string last = rest.substr(space == std::string::npos ? 0 : space + 1);

  if (space != std::string::npos && last.size() > 1 && last.size() < 5 && last[0] == '+' && last.find_first_not_of("0123456789", 1) == std::string::npos) {
    query.context = std::stoul(last.substr(1));
    rest = trimmed(rest.substr(0, space));
  }

  if (space != std::string::npos && last == "+block") {
    query.block = true;
    rest = trimmed(rest.substr(0, space));
  }

  query.place = rest;

  if (rest.empty()) error = "find needs a place to look";

  return error.empty();
}

bool readSpec(const std::vector<std::string>& blocks, Spec& spec, std::string& error) {
  enum class Target { none, read, find, edit, write, with };
  std::string line;
  std::string path;
  std::vector<std::string> body;
  Target target = Target::none;
  bool swapOpen = false;
  size_t headers = 0;
  size_t edits = 0;
  size_t headerLine = 0;
  size_t number = 0;
  size_t lastFind = 0;
  size_t current = 0;
  size_t block = 0;
  std::istringstream input;
  bool ended = true;
  bool more = true;

  auto fail = [&](const std::string& message) {
    error = "block " + std::to_string(block) + " line " + std::to_string(number) + ": " + message;
    return false;
  };

  // Hands the lines gathered since the last header to what that header made.
  auto finish = [&]() {
    if (target == Target::edit) spec.files[current].edits.back().body = body;

    // Only a final line break can leave an empty last line, since getline drops the line break of every line before it.
    if (target == Target::edit && !more && body.size() > 1 && body.back().empty() && spec.files[current].edits.back().kind == Kind::swapBlock) spec.files[current].edits.back().finalBlank = true;

    if (target == Target::with) spec.files[current].edits.back().replacement = body;

    // A file's last line break is not a blank line, so a write drops the one after the spec's final line break.
    if (target == Target::write && !more && !body.empty() && body.back().empty()) body.pop_back();

    if (target == Target::write) spec.files[current].body = body;

    if (target == Target::find && !checkFind(spec.queries.back(), body, error)) return false;

    bool stray = std::any_of(body.begin(), body.end(), [](const std::string& text) { return !blank(text); });

    if ((target == Target::none || target == Target::read) && stray) error = "text after a header that takes none";

    body.clear();
    return error.empty();
  };

  // The edits for a path go to one entry, and so do % edits after one find.
  auto entry = [&](const std::string& name) -> FileEdits& {
    size_t find = name == "%" ? lastFind : 0;
    auto file = std::find_if(spec.files.begin(), spec.files.end(), [&](const FileEdits& other) { return other.path == name && other.find == find; });
    current = file - spec.files.begin();

    if (file == spec.files.end()) spec.files.push_back({name, {}, false, {}, find, name == "%" && find == 0});

    return spec.files[current];
  };

  // A line break at the very end of a block leaves one more line, a blank one, so the loop goes on until getline has hit the end of the block.
  // The loop starts as if a block had just ended, so its first turn loads the first block.
  while (true) {
    more = !ended;
    line.clear();

    // A spec sent with CRLF line breaks is read as if sent with LF, so no \r reaches a file or a swap's text.
    if (more) {
      std::getline(input, line);
      ended = input.eof();

      if (line.ends_with('\r')) line.pop_back();
    }

    // A text line opening a block would join the lines of the block before.
    if (more && number == 0 && line.rfind("@@ ", 0) != 0) {
      number++;
      return fail("a block starts with an @@ header");
    }

    if (more && line.rfind("@@ ", 0) != 0) {
      number++;

      if (line.rfind("@@", 0) == 0) return fail("a header needs a space after its @@, and a text line that starts with @@ is written \\@@");

      // One backslash comes off any run of them in front of @@, so a text line can itself start with \@@.
      size_t marker = line.find_first_not_of('\\');
      bool escaped = marker != std::string::npos && marker > 0 && line.compare(marker, 2, "@@") == 0;
      body.push_back(escaped ? line.substr(1) : line);
      continue;
    }

    // @@ ... is no header: the swap above it reads on into the same lines.
    if (more && trimmed(line.substr(3)) == "...") {
      number++;

      if (target != Target::edit || !swapOpen) return fail("@@ ... goes between the lines of a swap");

      Edit& swap = spec.files[current].edits.back();

      if (swap.gap > 0) return fail("swap takes one @@ ...");

      if (body.empty()) return fail("swap needs a line above its @@ ... and one below it");

      swap.gap = body.size();
      continue;
    }

    if (!finish()) {
      number = headerLine;
      return fail(error);
    }

    // A block's end closes its last header, as the end of a spec would.
    if (!more && block < blocks.size()) {
      input.clear();
      input.str(blocks[block++]);
      ended = false;
      number = 0;
      swapOpen = false;
      target = Target::none;
      continue;
    }

    if (!more) break;

    number++;
    headerLine = number;
    std::string header = trimmed(line.substr(3));
    std::string verb = header.substr(0, header.find(' '));
    std::string rest = verb.size() < header.size() ? trimmed(header.substr(verb.size())) : "";
    bool afterSwap = swapOpen;
    swapOpen = false;
    headers++;

    if (verb == "again" && rest.empty()) {
      if (headers > 1) return fail("again goes first in its spec");

      target = Target::none;
      spec.again = true;
      continue;
    }

    if (verb == "with" && rest.empty()) {
      if (number == 1 && block > 1) return fail("with goes in the block of its swap, after the lines to find");

      if (!afterSwap) return fail("with follows a swap header and its lines");

      target = Target::with;
      continue;
    }

    if (verb == "read") {
      target = Target::read;
      spec.queries.emplace_back();

      if (!parseRead(rest, spec.queries.back(), error)) return fail(error);

      path = spec.queries.back().read.path;
      continue;
    }

    if (verb == "find" || verb == "find/") {
      target = Target::find;
      Query query;
      query.find = true;
      query.regex = verb == "find/";

      if (!parseFind(rest, query, error)) return fail(error);

      // A place is no one file, so an edit header after a find has to name its own, or %.
      spec.queries.push_back(query);
      lastFind = spec.queries.size();
      path.clear();
      continue;
    }

    if (verb == "write") {
      target = Target::write;

      if (rest.empty() || rest == "%") return fail("write needs a file");

      FileEdits& file = entry(rest);

      if (file.write) return fail(rest + " is written twice");

      path = rest;
      file.write = true;
      file.header = ++edits;
      continue;
    }

    target = Target::edit;
    Edit edit;

    if (!parseEdit(header, path, edit, error)) return fail(error);

    edit.header = ++edits;
    entry(path).edits.push_back(edit);
    swapOpen = edit.kind == Kind::swapBlock;
  }

  for (FileEdits& file : spec.files) {
    if (file.write && !file.edits.empty()) {
      error = file.path + " is both written and edited";
      return false;
    }

    for (Edit& edit : file.edits) {
      if (edit.kind == Kind::swapBlock && edit.body.empty()) {
        error = file.path + ": swap takes the lines to find under it, then @@ with and the lines to put in their place";
        return false;
      }

      if (edit.gap > 0 && edit.body.size() - edit.gap - (edit.finalBlank ? 1 : 0) == 0) {
        error = file.path + ": swap needs a line above its @@ ... and one below it";
        return false;
      }

      if (edit.kind != Kind::swap && edit.kind != Kind::swapAll && edit.kind != Kind::swapFound) continue;

      if (!checkSwap(file.path, edit, error)) return false;
    }
  }

  if (spec.queries.empty() && spec.files.empty() && !spec.again) error = "nothing to do";

  return error.empty();
}
