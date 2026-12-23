"""Summarizes the runs run.py recorded: each arm overall, then task by task.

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
