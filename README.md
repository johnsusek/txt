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


<picture><source media="(prefers-color-scheme: dark)" srcset="assets/bench-multi-line-dark.svg"><img src="assets/bench-multi-line-light.svg" width="840" alt="txt against Bash on 12 tasks holding 39 replacements: median time 10.2 s against 13.9 s, mean calls 1.0 against 1.9, mean output tokens 735 against 1,158, mean input tokens 28.9k against 41.2k."></picture>

##### A fresh Claude Code agent with `txt` or Bash as its only tool ran 12 tasks twice. The tasks hold 39 replacements and come from real sessions where an agent wrote a Python script to replace text. (Opus 5.5, medium effort)



<picture><source media="(prefers-color-scheme: dark)" srcset="assets/bench-single-edit-dark.svg"><img src="assets/bench-single-edit-light.svg" width="840" alt="Cycle time and output tokens per edit for 50 replayed single edits: txt 2.29 s and 275; sed through Bash 2.58 s and 260; Edit tool 2.85 s and 461; Python heredoc through Bash 3.01 s and 389; mcp-text-editor 5.68 s and 528, at 2.02 calls per edit where the others take 1."></picture>

##### To time one edit at a time, 50 Edit calls picked at random from real sessions were replayed through each tool. Cycle time is the median time from the previous result to the edit's result, so it includes the model writing the call. Output tokens are the mean per edit and count the reads a tool needs first: one for `txt`, 50 for the Edit tool and one per edit for [mcp-text-editor](https://github.com/tumf/mcp-text-editor). Cycle time leaves out the reads `txt` and the Edit tool made before the first edit. (Fable 5.2, low effort)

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

Download the archive for your platform from [Releases](https://github.com/johnsusek/txt/releases) and extract `txt`, or build it yourself. The macOS binary is universal, signed and notarized. The Linux binaries are statically linked, so they run on any distribution.

Point an MCP client at the binary. In Claude Code:

```bash
claude mcp add txt /path/to/txt
```

Other clients take the same command in their JSON configuration:

```json
{
  "mcpServers": {
    "txt": { "command": "/path/to/txt" }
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

## License

[MIT](LICENSE)
