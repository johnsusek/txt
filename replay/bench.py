"""Replays recorded Edit calls through each tool, against copies of their original files, and reports time, size and correctness.

Usage: bench.py EDITS TXT_BINARY TEXT_EDITOR_BINARY [ROUNDS]
EDITS is what sample.py wrote. Sizes are the characters of a call's JSON arguments and of the text it sends back."""
import json
import os
import shutil
import statistics
import sys
import tempfile

import client
from tools import shell, text_editor, txt

edits = [json.loads(line) for line in open(sys.argv[1])]
rounds = int(sys.argv[4]) if len(sys.argv) > 4 else 3
root = os.path.realpath(tempfile.mkdtemp(prefix="replay-"))
sessions = {"txt": client.start([sys.argv[2]]), "mcp-text-editor": client.start([sys.argv[3]])}
names = ["txt", "mcp-text-editor", "sed", "perl -0pi", "Python heredoc"]
commands = {"sed": shell.sed, "perl -0pi": shell.perl, "Python heredoc": shell.python}


def replay(name, edit, path, prefix):
  """Runs one edit through one tool and returns the edit's cost, with the read a server needs first kept apart."""
  if name == "txt":
    read = txt.read(sessions[name], path, prefix)
    return txt.run(sessions[name], edit, path, prefix), read

  if name == "mcp-text-editor":
    read = text_editor.read(sessions[name], path, prefix)
    return text_editor.run(sessions[name], edit, path, prefix), read

  return shell.run(commands[name](edit, path), prefix), None


costs = {name: [[] for _ in edits] for name in names}
reads = {name: [[] for _ in edits] for name in sessions}
wrong = {name: set() for name in names}

for _ in range(rounds):
  for index, edit in enumerate(edits):
    expected = edit["original"].replace(edit["old"], edit["new"]) if edit["replaceAll"] else edit["original"].replace(edit["old"], edit["new"], 1)

    for slot, name in enumerate(names):
      prefix = f"{root}/{slot}/{index}"
      path = prefix + edit["path"]
      os.makedirs(os.path.dirname(path), exist_ok=True)

      with open(path, "w", newline="") as file:
        file.write(edit["original"])

      cost, read = replay(name, edit, path, prefix)
      costs[name][index].append(cost)

      if read:
        reads[name][index].append(read)

      with open(path, newline="", errors="replace") as file:
        if file.read() != expected:
          wrong[name].add(index)

shutil.rmtree(root)


def column(runs, key):
  """One figure per edit: the median of its rounds."""
  return [statistics.median(run[key] for run in rounds_of) for rounds_of in runs]


sizes = [len(edit["original"]) for edit in edits]
print(f"{len(edits)} edits, {rounds} rounds, files of {min(sizes)} to {max(sizes)} characters (median {statistics.median(sizes):.0f})\n")
print("| Tool | Calls per edit | Time per edit | Correct | Sent, median | Received, median | Sent, total | Received, total |")
print("|---|---|---|---|---|---|---|---|")

for name in names:
  seconds = column(costs[name], "seconds")
  sent = column(costs[name], "sent")
  received = column(costs[name], "received")
  calls = column(costs[name], "calls")
  print(f"| {name} | {statistics.mean(calls):.2f} | {statistics.mean(seconds) * 1000:.1f} ms | {len(edits) - len(wrong[name])} | {statistics.median(sent):.0f} | {statistics.median(received):.0f} | {sum(sent):.0f} | {sum(received):.0f} |")

sent = [client.size({"file_path": edit["path"], "old_string": edit["old"], "new_string": edit["new"]} | ({"replace_all": True} if edit["replaceAll"] else {}), "") for edit in edits]
received = [len(edit["reply"]) for edit in edits]
print(f"| Edit tool (recorded) | 1.00 | | {len(edits)} | {statistics.median(sent):.0f} | {statistics.median(received):.0f} | {sum(sent)} | {sum(received)} |")

# Reads are compared over the files that both servers could read.
readable = [index for index in range(len(edits)) if not any(read["failed"] for name in sessions for read in reads[name][index])]
print(f"\n| Whole-file read ({len(readable)} files) | Time | Received, median | Received against the file's size |")
print("|---|---|---|---|")

for name in sessions:
  seconds = column([reads[name][index] for index in readable], "seconds")
  received = column([reads[name][index] for index in readable], "received")
  print(f"| {name} | {statistics.mean(seconds) * 1000:.1f} ms | {statistics.median(received):.0f} | {sum(received) / sum(sizes[index] for index in readable) - 1:+.1%} |")

for name in names:
  if wrong[name]:
    print(f"\n{name} wrong on edits {sorted(wrong[name])}")
