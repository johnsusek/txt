"""Prices recorded Edit calls in each tool's syntax. Input: one JSON array per line, [oldString, newString, structuredPatch]."""
import json
import sys
from collections import Counter

guard_length = int(sys.argv[2]) if len(sys.argv) > 2 else 16
anchor_length = 6
# What each call costs on top of its text. Edit and txt are tool calls, priced by their argument values alone, and txt's key is one of those.
wrappers = {
  "Python heredoc": "python3 - <<'EOF'\np=''; s=open(p).read()\nold=''''''\nnew=''''''\nassert s.count(old)==1\nopen(p,'w').write(s.replace(old,new))\nEOF\n",
  "perl -0pi": "perl -0pi -e 's/\\Q\\E//' \n",
  "literal binary": "agent-replace  '' ''\n",
  "txt": "abcd",
  "sed": "sed -i '' '' \n",
}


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

      while index < len(lines) and lines[index][:1] not in (" ", ""):
        if lines[index].startswith("-"):
          removed.append(lines[index][1:])
          number += 1
        elif lines[index].startswith("+"):
          added.append(lines[index][1:])

        index += 1

      yield start, removed, added, previous


def common_prefix(left, right):
  length = 0

  for first, second in zip(left, right):
    if first != second:
      break

    length += 1

  return length


def fragments(old, new):
  """Length of the old and new text for a change inside one line, each with an anchor that makes the old text unique."""
  prefix = common_prefix(old, new)
  limit = min(len(old), len(new)) - prefix
  suffix = common_prefix(old[::-1][:limit], new[::-1][:limit])
  return len(old) + len(new) - 2 * (prefix + suffix) + 2 * anchor_length


def guard(line):
  return line.strip()[:guard_length]


def txt_cost(hunks):
  cost = len(wrappers["txt"])

  for start, removed, added, previous in groups(hunks):
    if len(removed) > 1:
      header = f"@@ {start}-{start + len(removed) - 1} {guard(removed[0])} ... {guard(removed[-1])}"
    elif removed:
      header = f"@@ {start} {guard(removed[0])}"
    else:
      header = f"@@ {start - 1}+ {guard(previous)}"

    best = len(header) + 1 + sum(len(line) + 1 for line in added)

    if len(removed) == 1 and len(added) == 1:
      best = min(best, len(f"@@ {start}~") + 3 + fragments(removed[0], added[0]))

    cost += best

  return cost


def sed_cost(hunks):
  """One sed command per run: a line-addressed c, a or d, or an addressed s/// when one line changes into one line."""
  cost = 0

  for start, removed, added, previous in groups(hunks):
    if len(removed) > 1:
      address = f"{start},{start + len(removed) - 1}"
    elif removed:
      address = str(start)
    else:
      address = str(start - 1)

    # c\ or a\ and a newline, then every text line ends in a backslash and a newline.
    best = len(address) + 1 if not added else len(address) + 3 + sum(len(line) + 2 for line in added)

    if len(removed) == 1 and len(added) == 1:
      best = min(best, len(address) + len("s///") + fragments(removed[0], added[0]))

    cost += len(wrappers["sed"]) + best

  return cost


calls = 0
shifted = 0
totals = Counter()

for line in open(sys.argv[1], errors="replace"):
  old, new, hunks = json.loads(line)

  if not hunks or not old:
    continue

  calls += 1
  shifted += any(len(group[1]) != len(group[2]) for group in groups(hunks))
  both = len(old) + len(new)
  totals["Edit tool"] += both
  totals["Python heredoc"] += both + len(wrappers["Python heredoc"])
  totals["perl -0pi"] += both + len(wrappers["perl -0pi"])
  totals["literal binary"] += both + len(wrappers["literal binary"])
  totals["sed"] += sed_cost(hunks)
  totals["txt"] += txt_cost(hunks)

print(f"Edit calls replayed: {calls}")
print(f"calls that change the line count, so txt prints a shift: {shifted} ({shifted / calls:.1%})")

for tool, total in sorted(totals.items(), key=lambda pair: -pair[1]):
  print(f"{tool:<16}{total / calls:>6.0f} chars per call  {total / totals['Edit tool'] - 1:>+7.1%} against Edit")
