"""Replays an edit as the shell command an agent would write: sed by line number, perl -0pi, or a Python heredoc."""
import subprocess
import time

from client import size
from hunks import groups


def quoted(text):
  return "'" + text.replace("'", "'\\''") + "'"


def sed_text(lines):
  """The text of an a, c or i command: backslashes doubled, and a backslash before each newline inside it."""
  return "\\\n" + "\\\n".join(line.replace("\\", "\\\\") for line in lines)


def substitution(old, new):
  """s/old/new/ for the part of a line that changed, as a basic regex with its special characters escaped."""
  prefix = 0

  while prefix < min(len(old), len(new)) and old[prefix] == new[prefix]:
    prefix += 1

  suffix = 0

  while suffix < min(len(old), len(new)) - prefix and old[-1 - suffix] == new[-1 - suffix]:
    suffix += 1

  before = old[prefix:len(old) - suffix]
  after = new[prefix:len(new) - suffix]

  # An empty or repeated pattern would land on the wrong place, and sed has no check to catch it.
  if not before or old.count(before) != 1:
    before, after = old, new

  pattern = "".join("\\" + character if character in "\\.*[]^$/" else character for character in before)
  replacement = "".join("\\" + character if character in "\\&/" else character for character in after)
  return f"s/{pattern}/{replacement}/"


def sed(edit, path):
  commands = []

  for start, removed, added, _ in groups(edit["hunks"]):
    address = f"{start},{start + len(removed) - 1}" if len(removed) > 1 else str(start)

    if not added:
      command = address + "d"
    elif not removed and start == 1:
      command = "1i" + sed_text(added)
    elif not removed:
      command = f"{start - 1}a" + sed_text(added)
    else:
      command = address + "c" + sed_text(added)

    if len(removed) == 1 and len(added) == 1:
      command = min(command, address + substitution(removed[0], added[0]), key=len)

    commands.append(command)

  return f"sed -i '' {quoted(chr(10).join(commands))} {quoted(path)}"


def perl(edit, path):
  flags = "g" if edit["replaceAll"] else ""
  return f"perl -0pi -e 'BEGIN{{$o=shift;$n=shift}}s/\\Q$o\\E/$n/{flags}' -- {quoted(edit['old'])} {quoted(edit['new'])} {quoted(path)}"


def literal(text):
  """A Python string literal the way agents write them in heredocs: a raw triple-quoted string where the text allows one."""
  if "'''" in text or text.endswith("'") or text.endswith("\\"):
    return repr(text)

  return "r'''" + text + "'''"


def python(edit, path):
  check = "s.count(old)>=1" if edit["replaceAll"] else "s.count(old)==1"
  body = f"p={quoted(path)}; s=open(p).read()\nold={literal(edit['old'])}\nnew={literal(edit['new'])}\nassert {check}\nopen(p,'w').write(s.replace(old,new))"
  tag = "PYEOF" if "EOF" in body.split("\n") else "EOF"
  return f"python3 - <<'{tag}'\n{body}\n{tag}"


def live(items, command):
  """The Bash calls for a live session, one per edit."""
  return [], {index: [{"tool": "Bash", "arguments": {"command": command(edit, path)}}] for index, edit, path in items}


def run(command, prefix):
  started = time.perf_counter()
  finished = subprocess.run(["/bin/sh", "-c", command], capture_output=True, text=True, errors="replace")
  seconds = time.perf_counter() - started
  said = finished.stdout + finished.stderr
  return {"seconds": seconds, "sent": size({"command": command}, prefix), "received": size(said, prefix), "calls": 1, "failed": finished.returncode != 0}
