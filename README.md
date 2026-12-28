<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="assets/logo-dark.svg"><img src="assets/logo-light.svg" width="96" alt="txt logo"></picture></p>
<p align="center">A fast and lightweight C++ MCP server for searching, reading and editing text files.</p>
<p align="center"><a href="https://github.com/johnsusek/txt/actions/workflows/build.yml"><img src="https://github.com/johnsusek/txt/actions/workflows/build.yml/badge.svg" alt="Build"></a> <a href="https://github.com/johnsusek/txt/releases"><img src="https://img.shields.io/github/v/release/johnsusek/txt" alt="Release"></a> <a href="https://glama.ai/mcp/servers/johnsusek/txt"><img src="https://glama.ai/mcp/servers/johnsusek/txt/badges/score.svg" alt="Glama score"></a> <a href="#tests"><img src="https://img.shields.io/badge/tests-416-brightgreen" alt="416 tests"></a> <a href="#tests"><img src="https://img.shields.io/badge/coverage-97%25-brightgreen" alt="97% line coverage"></a> <a href="LICENSE"><img src="https://img.shields.io/github/license/johnsusek/txt" alt="MIT license"></a></p>


## Why?

Agents search for, read, and edit text files. A lot.

This is typically done through a mix of `grep`, `head`, `tail`, `sed`, `awk`, `perl`, and `python` scripts.

**txt** replaces this medley of tools with a single, fast c++ MCP server, built specifically for the tasks agents do most often.

Spend less time and less tokens on the most common tasks your agents perform.


> tl;dr give agents their own tools, stop making them use ours

## Example

An agent renames a variable in two files with one call:

```
@@ src/config.ts swap
export let timeout = 30
@@ with
export let timeoutSeconds = 30
@@ src/client.ts swap
import { timeout } from "./config"
@@ with
import { timeoutSeconds } from "./config"
@@ swap
connect(timeout)
@@ with
connect(timeoutSeconds)
```

The reply shows the lines as they now are:

```
src/config.ts:
1	export let timeoutSeconds = 30
2	export let retries = 3
src/client.ts:
1	import { timeoutSeconds } from "./config"
2	
3	connect(timeoutSeconds)
```

If any of the three swaps doesn't match, none of them are written.

## Benchmarks

The scripts are in [replay/](replay) and take edits from Claude Code transcripts, so you can run them on your own sessions. The edits behind these charts hold source code from our sessions, so they aren't in the repo.

### Per Task

A fresh agent ran twice, 12 tasks holding 39 text replacements, pulled from real sessions where an agent edited files through Bash (mostly `grep`, `cat` and `python`). (Opus 5.5, medium effort)

<picture><source media="(prefers-color-scheme: dark)" srcset="assets/bench-multi-line-dark.svg"><img src="assets/bench-multi-line-light.svg" width="840" alt="txt against Bash on 12 tasks holding 39 replacements: median time 10.2 s against 13.9 s, mean calls 1.0 against 1.9, mean output tokens 735 against 1,158, mean input tokens 28.9k against 41.2k."></picture>

### Per Edit

50 Edit calls picked at random from real sessions were replayed through each tool. (Fable 5.2, low effort)

<picture><source media="(prefers-color-scheme: dark)" srcset="assets/bench-single-edit-dark.svg"><img src="assets/bench-single-edit-light.svg" width="840" alt="Time and output tokens per edit for 50 replayed single edits: txt 2.46 s and 300; sed through Bash 2.43 s and 261; Python heredoc through Bash 3.01 s and 389; Edit tool 4.50 s and 463; mcp-text-editor 5.43 s and 530."></picture>
### Accuracy

Our suite has 400+ tests, with cases gathered from many other open source projects. 
- They cover **96.7% of lines, 99.3% of functions and 89.2% of branches**, measured with clang's source-based coverage.
- Property-based fuzzing (libFuzzer) runs random `swap` edits on random files and checks each result against an independent model. 
- Mutation testing (Mull) plants small bugs in the source to find the ones our tests miss.

## Tools `txt` replaces

| Tool | Header |
|---|---|
| `cat`, `head`, `tail`, `sed -n N,Mp` | `read`, whole or by line range |
| `grep`, `rg` | `find` with a text line, or `find/` for a regex |
| `ls`, `find -name`, `fd` | `find` with no text line |
| `ctags`-style lookups of what a file holds | `read PATH outline` |
| `sed -i`, `awk`, `perl -pi`, Python scripts that rewrite a file | `swap`, `N-M`, `*~` |
| `sd`, `fastmod`, `find \| xargs sed -i` | `find`, then `% *~` |
| Heredoc writes, `echo >>`, `tee` | `write`, `$+` |
| `patch`, Codex's `apply_patch` | Edits to many files in one call, all or nothing |

The same headers stand in for Claude Code's Read, Edit, Write, Grep and Glob, and for other editing MCP servers such as the filesystem server and mcp-text-editor.

## Requirements

- macOS 11 or later, or Linux on x86_64 or arm64.
- `clang++` with C++20 and libc++ to build (on Linux, your distribution's `libc++-dev`).
- An MCP client that starts servers over stdio. Both the 2026-07-28 protocol and the older `initialize` handshake (2024-11-05 to 2025-11-25) are answered.
- `jq` to run the tests. On Linux they also need `attr` and passwordless `sudo` for `chattr`.

## Build

```bash
make
```

The binary is `build/txt`. [nlohmann/json](https://github.com/nlohmann/json) is vendored, so there is nothing to install first.

## Install

With Node 18 or later, in Claude Code:

```bash
claude mcp add txt -- npx -y txt-mcp
```

Other clients take the same command in their JSON configuration:

```json
{
  "mcpServers": {
    "txt": { "command": "npx", "args": ["-y", "txt-mcp"] }
  }
}
```

To run it without Node, download the archive for your platform from [Releases](https://github.com/johnsusek/txt/releases), extract `txt` and use its path as the command. The macOS binary is universal, signed and notarized. The Linux binaries are statically linked, so they run on any distribution.

A relative path in a spec starts at the folder the client starts the server in.

## Usage

See [USAGE.md](USAGE.md) for the spec format, with examples of each header and what comes back.

## Tests

```bash
make test
```

## License

[MIT](LICENSE)
