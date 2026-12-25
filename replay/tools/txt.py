"""Replays an edit as one call to the txt MCP server: a swap, which names its lines by their text and so needs no read first."""
import json

from client import call
from hunks import groups


def escaped(text):
  return "\n".join("\\" + line if line.lstrip("\\").startswith("@@") else line for line in text.split("\n"))


def fragments(old, new, original):
  """The shortest piece of the old line that covers the change and sits in the file once, with what it becomes. None when no piece does."""
  prefix = 0

  while prefix < min(len(old), len(new)) and old[prefix] == new[prefix]:
    prefix += 1

  suffix = 0

  while suffix < min(len(old), len(new)) - prefix and old[-1 - suffix] == new[-1 - suffix]:
    suffix += 1

  first = prefix
  last = len(old) - suffix

  # Widen the piece a character at a time until the file holds it exactly once.
  while first > 0 or last < len(old):
    piece = old[first:last]

    if piece and original.count(piece) == 1 and piece == piece.strip():
      break

    first = max(first - 1, 0)
    last = min(last + 1, len(old))

  piece = old[first:last]

  if not piece or original.count(piece) != 1:
    return None

  return piece, new[first:len(new) - (len(old) - last)]


def block(path, old, new):
  # A blank last line in a swap stands for a blank line in the file, so a line break that ends both texts is left off both.
  if old.endswith("\n") and new.endswith("\n"):
    old, new = old[:-1], new[:-1]

  return f"@@ {path} swap\n{escaped(old)}" + (f"\n@@ with\n{escaped(new)}" if new else "")


def spec(path, edit):
  """The blocks an agent would send without having read the file: the shortest of a swap of the Edit call's own text, a swap of each run of changed lines, and a one-line swap."""
  if edit["replaceAll"]:
    if "\n" in edit["old"] + edit["new"]:
      raise ValueError(f"{path}: no swap replaces text that spans lines everywhere")

    return [f"@@ {path} *~\n{escaped(edit['old'])}" + (f"\n{escaped(edit['new'])}" if edit["new"] else "")]

  candidates = [[block(path, edit["old"], edit["new"])]]
  runs = list(groups(edit["hunks"]))

  if all(removed and edit["original"].count("\n".join(removed)) == 1 for _, removed, _, _ in runs):
    candidates.append([block(path, "\n".join(removed), "\n".join(added)) for _, removed, added, _ in runs])

  if len(runs) == 1 and len(runs[0][1]) == 1 and len(runs[0][2]) == 1:
    swap = fragments(runs[0][1][0], runs[0][2][0], edit["original"])

    if swap:
      candidates.append([f"@@ {path} *~\n{escaped(swap[0])}" + (f"\n{escaped(swap[1])}" if swap[1] else "")])

  return min(candidates, key=lambda blocks: len(json.dumps(blocks)))


def read(session, path, prefix):
  """Reads the whole file, for the comparison of what a read costs, and keeps the key the first read prints."""
  arguments = {"spec": [f"@@ read {path}"]}

  if "key" in session:
    arguments["key"] = session["key"]

  step = call(session, "tool", arguments, prefix)

  if "key" not in session and step["text"].startswith("key "):
    session["key"] = step["text"].split("\n", 1)[0][4:]

  return step


def run(session, edit, path, prefix):
  return call(session, "tool", {"spec": spec(path, edit)}, prefix)


def live(items, server):
  """The calls for a live session, one per edit."""
  return {index: [{"tool": f"mcp__{server}__tool", "arguments": {"spec": spec(path, edit)}}] for index, edit, path in items}
