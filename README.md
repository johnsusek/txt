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

These 12 multi-line edits come from real sessions where an agent wrote a Python script to replace text. A fresh Claude Code agent (Opus 5.5, medium effort) made each run:

| | `txt` | Bash | `txt` saves |
|---|---|---|---|
| Correct | 24/24 | 24/24 | |
| Median time | 10.2 s | 13.9 s | **36% faster** |
| Mean calls | 1.0 | 1.9 | **47% fewer** |
| Mean output tokens | 735 | 1158 | **37% fewer** |
| Mean input tokens | 28.9k | 41.2k | **30% fewer** |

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
