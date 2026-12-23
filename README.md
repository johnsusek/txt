<h1 align="center">txt</h1>

<p align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="assets/logo-dark.svg"><img src="assets/logo-light.svg" width="96" alt="txt logo"></picture></p>
<p align="center">A fast and lightweight C++ MCP server for searching, reading and editing text files.</p>


## Why?

Agents search for, read, and edit text files. A lot.

This is typically done through a mix of `grep`, `head`, `tail`, `sed`, `awk`, `perl`, and `python` scripts.

**txt** replaces this medley of tools with a single, fast c++ MCP server, built specifically for the tasks agents do most often.

Spend less time and less tokens on the most common tasks your agents perform.


> tl;dr give agents their own tools, stop making them use ours

## Benchmarks


| | `txt` | Bash | vs `txt` |
|---|---|---|---|
| Median time | 10.2 s | 13.9 s | **36% slower** |
| Mean calls | 1.0 | 1.9 | **90% more** |
| Mean output tokens | 735 | 1158 | **58% more** |
| Mean input tokens | 28.9k | 41.2k | **43% more** |
##### Two runs of 12 multi-line edits coming from real sessions where an agent wrote a Python script to replace text. (Opus 5.5, medium effort)



| Tool | Calls per edit | Cycle time | vs `txt` | Output tokens | vs `txt` |
|---|---|---|---|---|---|
| `txt` | 1 | 2.29 s | | 11,650 | |
| `sed` through Bash | 1 | 2.58 s | **13% slower** | 13,002 | **12% more** |
| Edit tool | 1 | 2.85 s | **24% slower** | 18,124 | **56% more** |
| Python heredoc through Bash | 1 | 3.01 s | **31% slower** | 19,450 | **67% more** |
| [mcp-text-editor](https://github.com/tumf/mcp-text-editor) | 2.02 | 5.68 s | **148% slower** | 26,402 | **127% more** |
##### To time one edit at a time, 50 Edit calls picked at random from real sessions were replayed through each tool. (Fable 5.2, low effort)

## Requirements

- macOS and `clang++` with C++20 to build.
- An MCP client that starts servers over stdio. Both the 2026-07-28 protocol and the older `initialize` handshake (2024-11-05 to 2025-11-25) are answered.
- `jq` to run the tests.

## Build

```bash
make
```

The binary is `build/txt`. [nlohmann/json](https://github.com/nlohmann/json) is vendored, so there is nothing to install first.

Releases coming soon!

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

See [USAGE.md](USAGE.md) for the spec format, with examples of each header and what comes back.

## Tests

```bash
make test
```
