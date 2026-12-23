"""Reads the transcripts of the sessions live.py ran and reports what each edit cost.

Usage: live_report.py WORK
Client time runs from a call being written to its result arriving. Cycle time runs from the message or result before a call to the call's own result, so it adds the model writing the call."""
import datetime
import glob
import json
import os
import re
import statistics
import sys
from collections import Counter

work = os.path.realpath(sys.argv[1])


def stamp(record):
  return datetime.datetime.fromisoformat(record["timestamp"].replace("Z", "+00:00"))


def calls_in(transcript, root):
  """Every tool call of a session in order: the edit it belongs to (None for setup), its two times, its output tokens and how it was permitted."""
  calls = {}
  order = []
  tokens = {}
  previous = None

  for line in open(transcript, errors="replace"):
    try:
      record = json.loads(line)
    except json.JSONDecodeError:
      continue

    message = record.get("message", {})
    content = message.get("content")

    if not isinstance(content, list) or "timestamp" not in record:
      continue

    # A message's blocks are written as separate lines that repeat its usage, so the largest figure is the message's.
    if record.get("type") == "assistant":
      tokens[message.get("id")] = max(tokens.get(message.get("id"), 0), message.get("usage", {}).get("output_tokens", 0))

    for block in content:
      # A message of mine starts the clock for the call that answers it.
      if record.get("type") == "user" and block.get("type") == "text":
        previous = stamp(record)

      if block.get("type") == "tool_use" and block["id"] not in calls:
        text = json.dumps(block["input"])
        found = re.search(re.escape(root) + r"/(\d+)/", text)
        setup = block["name"] in ("Read", "ToolSearch") or block["input"].get("spec", "").startswith("@@ read")
        calls[block["id"]] = {"edit": None if setup or not found else int(found.group(1)), "written": stamp(record), "message": message.get("id"), "after": previous}
        order.append(block["id"])

      if block.get("type") == "tool_result" and block["tool_use_id"] in calls and "result" not in calls[block["tool_use_id"]]:
        call = calls[block["tool_use_id"]]
        call["result"] = stamp(record)
        call["failed"] = bool(block.get("is_error"))
        call["permitted"] = record.get("permissionDecision", {}).get("reasonType", "none")
        previous = call["result"]

  return [calls[identifier] for identifier in order if "result" in calls[identifier]], tokens


print("| Tool | Edits | Correct | Calls per edit | Client time | Cycle time | Output tokens | Permitted by |")
print("|---|---|---|---|---|---|---|---|")

for session_file in sorted(glob.glob(os.path.join(work, "*", "session.json"))):
  root = os.path.dirname(session_file)
  session = json.load(open(session_file))
  edits = [json.loads(line) for line in open(session["edits"])][:session["count"]]
  transcripts = glob.glob(os.path.expanduser(f"~/.claude/projects/*/{session['session']}.jsonl"))

  if not transcripts:
    print(f"| {os.path.basename(root)} | no transcript | | | | | | |")
    continue

  calls, tokens = calls_in(transcripts[0], root)
  by_edit = {}

  for call in calls:
    if call["edit"] is not None:
      by_edit.setdefault(call["edit"], []).append(call)

  if not by_edit:
    print(f"| {os.path.basename(root)} | no timed calls yet | | | | | | |")
    continue

  correct = 0

  for index, edit in enumerate(edits):
    expected = edit["original"].replace(edit["old"], edit["new"]) if edit["replaceAll"] else edit["original"].replace(edit["old"], edit["new"], 1)

    with open(session["paths"][str(index)], newline="", errors="replace") as file:
      correct += file.read() == expected

  client = [sum((call["result"] - call["written"]).total_seconds() for call in group) * 1000 for group in by_edit.values()]
  cycle = [sum((call["result"] - call["after"]).total_seconds() for call in group) for group in by_edit.values() if all(call["after"] for call in group)]
  written = [sum(tokens.get(message, 0) for message in {call["message"] for call in group}) for group in by_edit.values()]
  permitted = Counter(call["permitted"] for group in by_edit.values() for call in group)
  count = sum(len(group) for group in by_edit.values())
  print(f"| {os.path.basename(root)} | {len(by_edit)} | {correct} | {count / max(len(by_edit), 1):.2f} | {statistics.median(client):.0f} ms median, {statistics.mean(client):.0f} mean | {statistics.median(cycle):.2f} s median, {statistics.mean(cycle):.2f} mean | {statistics.median(written):.0f} median, {sum(written)} total | {dict(permitted)} |")
