# Usage

The server's one tool, `tool`, takes two arguments: `spec`, and `key` once a call has printed one. A spec is a list of blocks, each a header that starts with `@@` followed by the lines it needs; a swap's `@@ with` goes in the swap's block. A call that reads two files sends:

```json
{
  "key": "v4k7",
  "spec": [
    "@@ read src/point.swift 1-20",
    "@@ read src/use.swift"
  ]
}
```

The examples below show each block's text with its JSON escapes undone, and the text that comes back.

## Read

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

## Outline

`outline` after a read's path prints only the lines that open an indented block, so a long file shows its types and functions before any of it is read.

```
@@ read src/point.swift outline
```

```
3	struct Point {
8	func main() {
10 lines
```

Of those lines, only the ones at the two shallowest indentations print, 200 at most. A line that starts with a closing bracket, or with a control word such as `if` or `return`, is left out. For a Markdown file the outline is the headings of its two shallowest levels. `@@ read src/point.swift 3-6 outline` outlines lines 3 to 6 alone, which shows what is inside one long type. Each line an outline prints whole counts as read, and the lines from one to the next are one block.

## Edit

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

After that call, an edit of line 7 without guards is refused, because its number moved and the agent has not seen the new one:

```
src/point.swift:7 needs guards or a new read: its number has not been shown since lines moved
```

## Swap lines

A swap names the lines to change by their text. They have to be in the file as written, indentation included, and sit there as one block exactly once. The lines under `@@ with` take their place, and without it the block is deleted.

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

The first line may start part way through a file line and the last may stop part way through one. The rest of those two lines goes in front of the first new line and behind the last, and the reply prints the lines around the edit as they now are:

```
@@ src/point.swift swap
Point())
@@ with
Point(x: 1))
```

```
src/point.swift:
7	
8	func main() {
9	  print(Point(x: 1))
10	}
```

## Find and swap

A find prints its matches, and `%` applies a swap to every file it matched. `@@ find src +2` would also print the two lines before and after each match, and `@@ find src +block` the indented block around each (the largest one of 40 lines or fewer), whose lines then count as read.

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

`%` with no find before it in its spec stands for the last find made under the key, until a call edits one of the files that find matched. After a call that only finds `Point` in `src`, the next call can swap on the lines it printed, and the reply names that find first:

```
@@ % :~
Point
Vector
```

```
% is find "Point" in src: 4 lines in 2 files
```

A find with no text line lists the files of its place, and `% 0+` or `% $+` then inserts the lines that follow at the top or the end of each:

```
@@ find src/*.swift
@@ % 0+
// Part of the Geometry module.
```

```
== src/point.swift (12 lines)
== src/use.swift (1 line)
src/point.swift: +1 from 1
src/use.swift: +1 from 1
```

## Refused edits

When a guard fails to match, nothing is written, and the error points at the nearest line that would match:

```
src/point.swift:5 expected "var x", found "var y = 0.0"; line 4 starts with it
```

If something else changes the file, the lines from that change down have to be read again:

```
src/point.swift:5 has to be read again: line 1 changed since it was read
```

## Headers

| Header | Effect |
|---|---|
| `@@ read PATH [N-M]...` | Print the file's lines with their numbers, or only lines N to M (`N-` runs to the end) |
| `@@ read PATH [N-M]... outline` | Print only the lines that open an indented block, at the two shallowest indentations among them, or a Markdown file's headings |
| `@@ find PLACE [+N]` | Print each line that holds the text on the next line, numbered, under `== PATH` for its file; `+N` adds the N lines before and after each, and `+block` in its place the indented block around each. With no text line, list the files in `PLACE` |
| `@@ find/ PLACE [+N]` | The same, with the text read as a regex |
| `@@ write PATH` | Make the file hold the lines that follow |
| `@@ PATH N-M [FIRST ... LAST]` | Replace lines N to M with the lines that follow |
| `@@ PATH N [FIRST]` | Replace line N |
| `@@ PATH N+ [FIRST]` | Insert the lines that follow after line N (`0+` for the top, `$+` for the end) |
| `@@ PATH swap` | Find the lines that follow, which sit in the file as one block exactly once |
| `@@ with` | Put the lines that follow in place of the swap's lines |
| `@@ PATH N~` | On line N, swap the text on the next line for the text on the line after it |
| `@@ PATH *~` | The same swap wherever the text is in the file |
| `@@ % *~` | `*~` in every file the find before it matched |
| `@@ % :~` | `N~` on every line the find before it matched |
| `@@ % 0+`, `@@ % $+` | `0+` or `$+` in every file the find before it matched or listed |

- A header without a path edits the same file as the header before it.
- `%` with no find before it in the spec stands for the key's last find, until a call edits one of its files.
- A `/` after `~` (`N~/`, `*~/`, `:~/`) reads the old text as an ECMAScript regex with the `u` flag, which matches within one line. In the new text `$1` stands for the first group, `$<name>` for a named one, `$&` for the match and `$$` for a dollar sign.
- An edit header with no lines after it deletes the range.
- `FIRST` and `LAST` are optional guards, with ` ... ` between the two. In `FIRST ... LAST`, leaving one side out stands for a blank line.
- A `PLACE` is a file, a folder or a pattern with `*`, `**`, `?`, `[]` and `{a,b}`. Hidden folders and whatever a `.gitignore` names are skipped, unless the `PLACE` names them. A find prints 200 lines at most, each cut at 300 characters, and every line it prints whole counts as read.
- A `PATH` or `PLACE` can hold spaces, written as they are, and each header takes one.
- A text line that starts with `@@` is written `\@@`.
- A line break at the very end of a block is followed by one more line, a blank one, which an edit or swap writes. A write, a find and a one-line swap ignore it.
