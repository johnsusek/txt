"""Reads the structuredPatch hunks that Claude Code records with each Edit call."""


def groups(hunks):
  """Yields (first old line number, removed lines, added lines, context line before) for each run of changed lines."""
  for hunk in hunks:
    lines = hunk["lines"]
    number = hunk["oldStart"]
    index = 0
    previous = ""

    while index < len(lines):
      if lines[index][:1] in (" ", ""):
        previous = lines[index][1:]
        number += 1
        index += 1
        continue

      removed = []
      added = []
      start = number

      # A line that starts with a backslash is the "No newline at end of file" note, and belongs to neither side.
      while index < len(lines) and lines[index][:1] not in (" ", ""):
        if lines[index].startswith("-"):
          removed.append(lines[index][1:])
          number += 1
        elif lines[index].startswith("+"):
          added.append(lines[index][1:])

        index += 1

      if removed or added:
        yield start, removed, added, previous


def patched(original, hunks):
  """The text the hunks turn the original into, working from the last run up so that line numbers hold."""
  lines = original.split("\n")

  for start, removed, added, _ in reversed(list(groups(hunks))):
    lines[start - 1:start - 1 + len(removed)] = added

  return "\n".join(lines)
