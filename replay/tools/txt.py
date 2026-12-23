"""Replays an edit as one call to the txt MCP server."""
from client import call
from hunks import groups

guard_length = 16


def guard(line):
  """How a line starts, cut short of anything the header would read as its ' ... ' separator."""
  text = line.strip()[:guard_length]
  separator = f" {text} ".find(" ... ")

  if separator != -1:
    text = text[:max(separator - 1, 0)].strip()

  return text


def escaped(line):
  return "\\" + line if line.lstrip("\\").startswith("@@") else line


def fragments(old, new):
  """The shortest piece of the old line that covers the change and sits on it once, with what it becomes. None when no piece does."""
  prefix = 0

  while prefix < min(len(old), len(new)) and old[prefix] == new[prefix]:
    prefix += 1

  suffix = 0

  while suffix < min(len(old), len(new)) - prefix and old[-1 - suffix] == new[-1 - suffix]:
    suffix += 1

  first = prefix
  last = len(old) - suffix

  # Widen the piece a character at a time until the line holds it exactly once.
  while first > 0 or last < len(old):
    piece = old[first:last]

    if piece and old.count(piece) == 1 and piece == piece.strip():
      break

    first = max(first - 1, 0)
    last = min(last + 1, len(old))

  piece = old[first:last]

  if not piece or old.count(piece) != 1:
    return None

  return piece, new[first:len(new) - (len(old) - last)]


def header(path, start, removed, previous):
  if len(removed) > 1:
    return f"@@ {path}{start}-{start + len(removed) - 1} {guard(removed[0])} ... {guard(removed[-1])}"

  if removed:
    return f"@@ {path}{start} {guard(removed[0])}".rstrip()

  if start == 1:
    return f"@@ {path}0+"

  return f"@@ {path}{start - 1}+ {guard(previous)}".rstrip()


def spec(path, hunks):
  """The spec an agent would write: a range header per run of changed lines, or a one-line swap where that is shorter."""
  lines = []
  name = path + " "

  for start, removed, added, previous in groups(hunks):
    block = [header(name, start, removed, previous)] + [escaped(line) for line in added]
    swap = fragments(removed[0], added[0]) if len(removed) == 1 and len(added) == 1 else None

    if swap:
      body = [escaped(swap[0])] + ([escaped(swap[1])] if swap[1] else [])
      shorter = [f"@@ {name}{start}~"] + body

      if len("\n".join(shorter)) < len("\n".join(block)):
        block = shorter

    lines += block
    name = ""

  # The newline at the end is what keeps a blank last line in the text.
  return "\n".join(lines) + "\n"


def read(session, path, prefix):
  """Reads the whole file, which is what lets the server accept a range edit, and keeps the key the first read prints."""
  arguments = {"spec": f"@@ read {path}"}

  if "key" in session:
    arguments["key"] = session["key"]

  step = call(session, "txt", arguments, prefix)

  if "key" not in session and step["text"].startswith("key "):
    session["key"] = step["text"].split("\n", 1)[0][4:]

  return step


def run(session, edit, path, prefix):
  return call(session, "txt", {"spec": spec(path, edit["hunks"]), "key": session["key"]}, prefix)


def live(items, server):
  """The calls for a live session: one read of every edit's lines, which prints the key, then a call per edit."""
  reads = []
  timed = {}

  for index, edit, path in items:
    runs = list(groups(edit["hunks"]))
    first = max(runs[0][0] - 1, 1)
    last = max(runs[-1][0] + len(runs[-1][1]) - 1, first)
    reads.append(f"@@ read {path} {first}-{last}")
    timed[index] = [{"tool": f"mcp__{server}__txt", "arguments": {"spec": spec(path, edit["hunks"]), "key": "<the key the read printed>"}}]

  return [{"tool": f"mcp__{server}__txt", "arguments": {"spec": "\n".join(reads)}}], timed
