"""Summarizes the runs run.py recorded: each arm overall, then task by task, then, from the recorded event streams, where the txt arm's calls went.

Usage: report.py WORK [SNAPSHOT]
With SNAPSHOT, every run's folder is checked again, which picks up a task whose check was corrected after it ran."""
import json
import os
import statistics
import sys

from check import tree, verdict
from tasks import tasks

results = [json.loads(line) for line in open(os.path.join(sys.argv[1], "results.jsonl"))]

if len(sys.argv) > 2:
  mined = os.path.join(sys.argv[1], "tasks.json")
  by_id = {task["id"]: task for task in (json.load(open(mined)) if os.path.exists(mined) else tasks)}
  trees = {}

  for result in results:
    task = by_id[result["task"]]
    source = task.get("snapshot", sys.argv[2])
    trees.setdefault(source, tree(source))
    result["correct"], result["wrong"] = verdict(task, trees[source], os.path.join(sys.argv[1], result["arm"], result["task"], str(result["repeat"])))

arms = sorted({result["arm"] for result in results}, key=lambda arm: arm != "txt")
measures = [("seconds", "Seconds", ".1f"), ("calls", "Tool calls", ".1f"), ("turns", "Turns", ".1f"), ("output_tokens", "Output tokens", ".0f"), ("input_tokens", "Input tokens", ".0f")]


def figure(runs, key, form, mean=False):
  values = [run[key] for run in runs if run[key] is not None]
  return format(statistics.mean(values) if mean else statistics.median(values), form) if values else ""


print(f"{len(results)} runs, model {', '.join(sorted({str(result['model']) for result in results}))}\n")
print("| Arm | Runs | Right | " + " | ".join(f"{title}, median | {title}, mean" for _, title, _ in measures) + " |")
print("|---|---|---|" + "---|---|" * len(measures))

for arm in arms:
  runs = [result for result in results if result["arm"] == arm]
  cells = " | ".join(f"{figure(runs, key, form)} | {figure(runs, key, form, mean=True)}" for key, _, form in measures)
  print(f"| {arm} | {len(runs)} | {sum(run['correct'] for run in runs)} | {cells} |")

print("\n| Task | " + " | ".join(f"{arm}: right | {arm}: seconds | {arm}: calls | {arm}: output tokens" for arm in arms) + " |")
print("|---|" + "---|---|---|---|" * len(arms))

for task in dict.fromkeys(result["task"] for result in results):
  cells = []

  for arm in arms:
    runs = [result for result in results if result["arm"] == arm and result["task"] == task]
    cells.append(f"{sum(run['correct'] for run in runs)} of {len(runs)} | {figure(runs, 'seconds', '.1f')} | {figure(runs, 'calls', '.1f')} | {figure(runs, 'output_tokens', '.0f')}")

  print(f"| {task} | " + " | ".join(cells) + " |")

streams = os.path.join(sys.argv[1], "streams", "txt")

if not os.path.isdir(streams):
  sys.exit()


def txt_calls(path):
  """Each txt call of one recorded run, in order, as its blocks and whether its result was marked as an error."""
  events = [json.loads(line) for line in open(path) if line.startswith("{")]
  errors = {block["tool_use_id"]: block.get("is_error", False) for event in events if event.get("type") == "user" and isinstance(event["message"].get("content"), list) for block in event["message"]["content"] if block.get("type") == "tool_result"}
  uses = [block for event in events if event.get("type") == "assistant" for block in event["message"]["content"] if block.get("type") == "tool_use"]
  return [(use["input"].get("spec", []), errors.get(use["id"], False)) for use in uses]


def lookup(blocks):
  verbs = [line[3:].split(" ")[0] for block in blocks for line in block.split("\n") if line.startswith("@@ ")]
  return all(verb in ("read", "find", "find/") for verb in verbs)


columns = ["Runs", "One call", "Lookups before the first edit", "Refused edit calls", "Characters after a refusal", "Lookups after the last edit", "@@ again calls", "Swaps with @@ ...", "Calls with a block ending in a line break (wrong runs)"]
correct = {(result["task"], result["repeat"]): result["correct"] for result in results if result["arm"] == "txt"}
rows = {}

for task in sorted(os.listdir(streams)):
  row = rows.setdefault(task, [0] * 10)

  for name in os.listdir(os.path.join(streams, task)):
    calls = txt_calls(os.path.join(streams, task, name))
    edits = [index for index, (blocks, _) in enumerate(calls) if not lookup(blocks)]
    broken = [blocks for index, (blocks, _) in enumerate(calls) if index in edits and any(block.endswith("\n") for block in blocks)]
    row[0] += 1
    row[1] += len(calls) == 1
    row[2] += edits[0] if edits else len(calls)
    row[3] += sum(calls[index][1] for index in edits)
    row[4] += sum(len("\n".join(calls[index + 1][0])) for index in edits if calls[index][1] and index + 1 < len(calls) and not lookup(calls[index + 1][0]))
    row[5] += len(calls) - 1 - edits[-1] if edits else 0
    row[6] += sum(bool(blocks) and blocks[0].startswith("@@ again") for blocks, _ in calls)
    row[7] += sum(block.split("\n").count("@@ ...") for blocks, _ in calls for block in blocks)
    row[8] += len(broken)
    row[9] += bool(broken) and not correct.get((task, int(name.split(".")[0])), True)

rows["all"] = [sum(row[index] for row in rows.values()) for index in range(10)]
print("\ntxt calls\n\n| Task | " + " | ".join(columns) + " |")
print("|---|" + "---|" * len(columns))

for task, row in rows.items():
  print(f"| {task} | " + " | ".join(str(value) for value in row[:8]) + f" | {row[8]} ({row[9]}) |")
