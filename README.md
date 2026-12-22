# txt

<img src="assets/logo.svg" width="96" alt="txt logo">

An MCP server that gives coding agents one tool for text work. One call reads, searches and edits files, and an edit names its lines by number without repeating the text it replaces.

## Why?

The hypothesis: an agent that does its text work through one tool spends fewer tokens and less time than one that reaches for `grep`, `head`, `tail`, `sed`, `awk`, `perl` and one-off Python scripts.

It comes from 71,212 shell calls recorded in about five months of Claude Code transcripts:

- Text work is most of what an agent does in a shell. 39% of the calls searched file contents, 30% read a slice of a file, 16% edited files in place, and 51% trimmed their output through `head` or `tail` (one call can do several of these).
- A scripting language ran in 21% of the calls, and scripting languages start slowly: Python takes 17 ms and Node 53 ms, against 4 ms for a compiled binary.
- Most of that Python was find-and-replace, since 64% of the Python calls replaced strings in a file. They were not `sed` calls because 91% of them had text spanning several lines, every one held characters `sed` treats specially, 66% made several replacements, up to 42% touched several files, and 64% checked that the old text was there before writing.
- A find-and-replace edit has to spell out the old text to say where the change goes. In recorded calls to Claude Code's Edit tool, about half of what the agent wrote was old text or repeated context. A line range, checked against how its first and last lines start, picks out the same lines in a few words.
- Every call is a round trip, so a batch of operations in one call saves some of them, and so does a find whose matches become the edit targets.

Rewriting `sed` or `awk` alone would gain nothing, because both start in 2 ms, so the saving has to come from shorter calls and fewer of them.

So far, 500 recorded edits have been replayed against their original files with an early build, which ran as a shell command:

| Tool | Per edit | Correct | Median command |
|---|---|---|---|
| `sed` by line number, no check | 2.3 ms | 499 | 228 characters |
| `txt` | 3.4 ms | 500 | 259 characters |
| `perl -0pi` | 4.2 ms | 500 | 404 characters |
| Python heredoc | 17.7 ms | 500 | 470 characters |

The same edits came out 29% shorter than they had been as calls to the Edit tool (a median of 286 characters a call against 403).

The time half of the hypothesis is still open. An agent's shell call costs about 20 ms before the tool starts, and a permission check on the command can add another 100 ms, so one edit through a shell took 24 ms against 6 ms for the Edit tool. Calls to the MCP server skip the shell and have not been timed yet. Batching has not been timed either, and sizes were counted in characters, not tokens.

## Features

- The `txt` tool takes reads, finds, edits and whole-file writes in one call. Reads and finds run first, and nothing is written in any file unless every edit passes its checks.
- A line-range edit is refused unless its lines were read under the caller's key and have not changed since, and unless the first and last line start with the text the edit gives.
- Swaps are literal or regex, and work on one line, across a file, or across every file a find matched.
- Files are written to a temp file and renamed in. Mode, extended attributes, ACLs, CRLF line endings and a missing final newline are kept. A file with several hard links is written in place, so all its names show the edit.
- A call that succeeds prints only how many places a swap changed and how far lines moved, or `ok` when there is neither.
- A refused edit comes back as an error the agent can read, naming the line and what is there.

## Requirements

- macOS and `clang++` with C++20 to build.
- An MCP client that starts servers over stdio. Both the 2026-07-28 protocol and the older `initialize` handshake (2024-11-05 to 2025-11-25) are answered.
- `jq` to run the tests.

## Build

```bash
make
```

The binary is `build/txt`. [nlohmann/json](https://github.com/nlohmann/json) is vendored, so there is nothing to install first.

## Install

Point an MCP client at the binary. In Claude Code:

```bash
claude mcp add txt /path/to/txt/build/txt
```

Other clients take the same command in their JSON configuration:

```json
{
  "mcpServers": {
    "txt": { "command": "/path/to/txt/build/txt" }
  }
}
```

A relative path in a spec starts at the folder the client starts the server in.

## Usage

The `txt` tool takes two arguments: `spec`, and `key` once a call has printed one. A spec is a list of headers that start with `@@`, each followed by the lines it needs. The examples below show the `spec` an agent sends and the text that comes back.

### Read

```
@@ read src/point.swift
```

```
key v4k7
1	import Foundation
2	
3	struct Point {
4	  var x = 0
5	  var y = 0
6	}
7	
8	func main() {
9	  print(Point())
10	}
```

A read or find without a key prints `key KEY` first. Pass that key on every later call and never share it between agents, because it records which lines an agent has seen, and only those lines can be replaced. Keys are held in the server's memory, so a restarted server knows none of the old ones and a read without a key gets a new one.

### Edit

With `key` set to `v4k7`, this spec replaces lines 4 to 5 and inserts a line after line 8. `var x ... var y` and `func main` are guards: how the lines at those numbers start now, before the edit, leading whitespace aside.

```
@@ src/point.swift 4-5 var x ... var y
  var x = 0.0
  var y = 0.0
  var z = 0.0
@@ 8+ func main
  let point = Point()
```

```
src/point.swift: +1 from 6, +2 from 9
```

Every line number refers to the file as it was before the call. The report says old line 6 and the lines after it now sit 1 line lower, and old line 9 onward 2 lines lower.

### Find and swap

A find prints its matches, and `%` applies a swap to every file it matched.

```
@@ find src
Point
@@ % *~
Point
Vector
```

```
== src/point.swift
3	struct Point {
10	  let point = Point()
11	  print(Point())
== src/use.swift
1	let origin = Point()
src/point.swift: 3 swapped
src/use.swift: 1 swapped
```

### Refused edits

When a guard fails to match, nothing is written, and the error points at the nearest line that would match:

```
src/point.swift:5 expected "var x", found "var y = 0.0"; line 4 starts with it
```

If something else changes the file, the lines from that change down have to be read again:

```
src/point.swift:5 has to be read again: line 1 changed since it was read
```

### Headers

| Header | Effect |
|---|---|
| `@@ read PATH [N-M]...` | Print the file's lines with their numbers, or only lines N to M (`N-` runs to the end) |
| `@@ find PLACE` | Print each line that holds the text on the next line, numbered, under `== PATH` for its file |
| `@@ find/ PLACE` | The same, with the text read as a regex |
| `@@ write PATH` | Make the file hold the lines that follow |
| `@@ PATH N-M FIRST ... LAST` | Replace lines N to M with the lines that follow |
| `@@ PATH N FIRST` | Replace line N |
| `@@ PATH N+ FIRST` | Insert the lines that follow after line N (`0+` for the top) |
| `@@ PATH N~` | On line N, swap the text on the next line for the text on the line after it |
| `@@ PATH *~` | The same swap wherever the text is in the file |
| `@@ % *~` | `*~` in every file the find before it matched |
| `@@ % :~` | `N~` on every line the find before it matched |

- A header without a path edits the same file as the header before it.
- A `/` after `~` (`N~/`, `*~/`, `:~/`) reads the old text as an ECMAScript regex that matches within one line. `$1` in the new text stands for the first group.
- An edit header with no lines after it deletes the range.
- A `PLACE` is a file, a folder or a pattern with `*`, `**`, `?`, `[]` and `{a,b}`. A find prints 200 lines at most, each cut at 300 characters.
- A `PATH` or `PLACE` can hold spaces, written as they are, and each header takes one.
- A text line that starts with `@@` is written `\@@`.

## Tests

```bash
make test
```
