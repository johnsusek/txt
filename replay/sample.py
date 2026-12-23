"""Picks recorded Edit calls that carry their original file out of Claude Code transcripts.

Usage: sample.py TRANSCRIPTS OUTPUT [COUNT] [SEED]
Writes one JSON object per line: path, old, new, original, hunks, replaceAll, reply. The output holds source code from the transcripts, so keep it out of the repo."""
import glob
import json
import os
import random
import sys

from hunks import patched

transcripts = sys.argv[1]
output = sys.argv[2]
count = int(sys.argv[3]) if len(sys.argv) > 3 else 500
random.seed(int(sys.argv[4]) if len(sys.argv) > 4 else 1)


def edit_from(line):
  """The Edit call a transcript line records, or None if it holds none that every tool can replay."""
  try:
    record = json.loads(line)
  except json.JSONDecodeError:
    return None

  result = record.get("toolUseResult")
  content = record.get("message", {}).get("content")

  if record.get("type") != "user" or not isinstance(result, dict) or not isinstance(content, list):
    return None

  original = result.get("originalFile")
  old = result.get("oldString")
  new = result.get("newString")
  hunks = result.get("structuredPatch")
  everywhere = result.get("replaceAll", False)

  if not isinstance(original, str) or not old or not isinstance(new, str) or not hunks or result.get("userModified"):
    return None

  if not everywhere and original.count(old) != 1:
    return None

  expected = original.replace(old, new) if everywhere else original.replace(old, new, 1)

  # Line-numbered tools work from the hunks, so the hunks have to describe the same change.
  if patched(original, hunks) != expected:
    return None

  reply = content[0].get("content", "")

  if not isinstance(reply, str):
    reply = "".join(block.get("text", "") for block in reply)

  return {"id": content[0].get("tool_use_id"), "path": result["filePath"], "old": old, "new": new, "original": original, "hunks": hunks, "replaceAll": everywhere, "reply": reply}


seen = set()
chosen = []
eligible = 0

for path in sorted(glob.glob(os.path.join(transcripts, "**", "*.jsonl"), recursive=True)):
  with open(path, errors="replace") as transcript:
    for line in transcript:
      if '"originalFile":"' not in line:
        continue

      edit = edit_from(line)

      if edit is None or edit["id"] in seen:
        continue

      seen.add(edit["id"])
      eligible += 1

      # Reservoir sampling keeps every eligible call equally likely without holding them all.
      if len(chosen) < count:
        chosen.append(edit)
        continue

      slot = random.randrange(eligible)

      if slot < count:
        chosen[slot] = edit

with open(output, "w") as file:
  for edit in chosen:
    file.write(json.dumps(edit) + "\n")

print(f"{eligible} eligible Edit calls, {len(chosen)} written to {output}")
