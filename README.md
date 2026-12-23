<h1 align="center">txt</h1>

<p align="center"><img src="assets/logo.svg" width="96" alt="txt logo"></p>

An incredibly fast C++ MCP server for searching, reading and editing text files.

## Why?

A large amount of what an agent does in tool calls is search for and edit files. 

Currently, this is done through a mix of `grep`, `head`, `tail`, `sed`, `awk`, `perl`, and `python` scripts.

**txt** replaces this medley of tools with a single, fast c++ MCP server, built specifically for the tasks agents do most often.

This allows us to achieve less time per edit, using less tokens per call.

Operations can be batched together into a single tool call, instead of multiple calls and turns.

tl;dr give agents their own tools, stop making them use ours

## Benchmarks

To test it, 500 recorded Edit calls were replayed against copies of their original files, each through the call an agent would write for that tool. `txt` and [mcp-text-editor](https://github.com/tumf/mcp-text-editor), another MCP server that edits by line range, ran over stdio, and the shell tools ran under `/bin/sh -c`:

| Tool | Calls per edit | Time per edit | Correct | Sent | Received |
|---|---|---|---|---|---|
| `txt` | 1 | 0.8 ms | 500 | 252 | 64 |
| mcp-text-editor | 2.05 | 1.6 ms | 500 | 598 | 701 |
| `sed` by line number, no check | 1 | 6.5 ms | 500 | 249 | 0 |
| `perl -0pi` | 1 | 7.9 ms | 500 | 498 | 0 |
| Python heredoc | 1 | 21.6 ms | 500 | 564 | 0 |
| Edit tool, as recorded | 1 | | 500 | 468 | 154 |

Sent is the median number of characters in a call's JSON arguments, and Received the median in the text that comes back. Time per edit leaves out the overhead an agent's client puts on each call.

- Across all 500 edits the `txt` calls held 40% fewer characters than the Edit calls and 45% fewer than the mcp-text-editor calls.
- A mcp-text-editor patch has to include a hash of the exact lines it replaces, and only a get of those lines returns that hash, so every edit starts with a second call that sends the old lines back. In both directions together it moved 3.3 times the characters `txt` did.
- `sed` matched `txt` in size because it checks nothing, so a stale line number writes over the wrong lines.
- Every file was under 10,000 characters.

The first 50 of those edits were then run through Claude Code, in a headless session per tool with one edit per turn, and timed from the session transcripts:

| Tool | Calls per edit | Client time | Cycle time | Output tokens | Output tokens, total |
|---|---|---|---|---|---|
| `txt` | 1 | 20 ms | 2.45 s | 172 | 11,754 |
| `sed` through Bash | 1 | 44 ms (120% slower) | 2.71 s (11% slower) | 194 (13% more) | 12,943 (10% more) |
| Edit tool | 1 | 22 ms (10% slower) | 3.08 s (26% slower) | 250 (45% more) | 17,248 (47% more) |
| Python heredoc through Bash | 1 | 65 ms (225% slower) | 3.40 s (39% slower) | 278 (62% more) | 18,597 (58% more) |
| mcp-text-editor | 2.04 | 36 ms (80% slower) | 6.03 s (146% slower) | 456 (165% more) | 26,158 (123% more) |

Client time runs from a call being written to its result arriving, and cycle time from the request arriving to the edit's last result, so it adds the model writing the call. Both are medians, as is the first token column, and the figures in parentheses compare each tool with `txt`. Every tool got all 50 edits right.

Batching has not been timed. `replay/sample.py` picks the edits out of Claude Code transcripts, `replay/bench.py` replays them, and `replay/live.py` runs them through Claude Code for `replay/live_report.py` to time.

## Features

- The `txt` tool takes reads, finds, edits and whole-file writes in one call. Reads and finds run first, and nothing is written in any file unless every edit passes its checks.
- A line-range edit is refused unless its lines were read under the caller's key and have not changed since. It can also give how its first and last line start, and is then refused if they start otherwise.
- A block of whole lines can be swapped for another by its text alone, with no line numbers and no read first, as long as the block is in the file exactly once.
- Swaps within a line are literal or regex, and work on one line, across a file, or across every file a find matched.
- A find can print the lines around each match, and every line it prints counts as read.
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

With `key` set to `v4k7`, this spec replaces lines 4 to 5 and inserts a line after line 8. `var x ... var y` and `func main` are guards: how the lines at those numbers start now, before the edit, leading whitespace aside. Guards are optional. Without one, an insertion needs the line it follows to have been read under the key, as a replaced line always does.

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

### Swap lines

A swap names the lines to change by their text. They have to match whole lines of the file, indentation included, and sit there as one block exactly once. The lines under `@@ with` take their place, and without it the block is deleted.

```
@@ src/point.swift swap
  var x = 0
  var y = 0
@@ with
  var x = 0.0
  var y = 0.0
  var z = 0.0
```

```
src/point.swift: +1 from 6
```

### Find and swap

A find prints its matches, and `%` applies a swap to every file it matched. `@@ find src +2` would also print the two lines before and after each match.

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
| `@@ find PLACE [+N]` | Print each line that holds the text on the next line, numbered, under `== PATH` for its file; `+N` adds the N lines before and after each |
| `@@ find/ PLACE [+N]` | The same, with the text read as a regex |
| `@@ write PATH` | Make the file hold the lines that follow |
| `@@ PATH N-M [FIRST ... LAST]` | Replace lines N to M with the lines that follow |
| `@@ PATH N [FIRST]` | Replace line N |
| `@@ PATH N+ [FIRST]` | Insert the lines that follow after line N (`0+` for the top) |
| `@@ PATH swap` | Find the lines that follow, which sit in the file as one block exactly once |
| `@@ with` | Put the lines that follow in place of the swap's lines |
| `@@ PATH N~` | On line N, swap the text on the next line for the text on the line after it |
| `@@ PATH *~` | The same swap wherever the text is in the file |
| `@@ % *~` | `*~` in every file the find before it matched |
| `@@ % :~` | `N~` on every line the find before it matched |

- A header without a path edits the same file as the header before it.
- A `/` after `~` (`N~/`, `*~/`, `:~/`) reads the old text as an ECMAScript regex that matches within one line. `$1` in the new text stands for the first group.
- An edit header with no lines after it deletes the range.
- `FIRST` and `LAST` are optional guards, with ` ... ` between the two. In `FIRST ... LAST`, leaving one side out stands for a blank line.
- A `PLACE` is a file, a folder or a pattern with `*`, `**`, `?`, `[]` and `{a,b}`. A find prints 200 lines at most, each cut at 300 characters, and every line it prints whole counts as read.
- A `PATH` or `PLACE` can hold spaces, written as they are, and each header takes one.
- A text line that starts with `@@` is written `\@@`.

## Tests

```bash
make test
```
