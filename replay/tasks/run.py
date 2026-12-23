"""Gives each task to a fresh headless Claude Code agent, once with only txt and once with only Bash, and records what each run took.

Usage: run.py SNAPSHOT WORK TXT_BINARY REPEATS [TASK...]
SNAPSHOT is a git repo holding the code the tasks are written for. If WORK holds a tasks.json, as mine.py writes, its tasks run in place of the written ones, each on the snapshot it names. Results go to WORK/results.jsonl, one line per run, and a run already there is skipped. Each run's whole event stream goes to WORK/streams/ARM/TASK/REPEAT.jsonl. report.py reads both."""
import json
import os
import shutil
import subprocess
import sys
import threading
import time

from check import tree, verdict
from tasks import tasks

snapshot_root, work, txt_binary = [os.path.realpath(path) for path in sys.argv[1:4]]
repeats = int(sys.argv[4])
wanted = sys.argv[5:]
results_path = os.path.join(work, "results.jsonl")
mined = os.path.join(work, "tasks.json")
lock = threading.Lock()
trees = {}

if os.path.exists(mined):
  tasks = json.load(open(mined))

arms = {
  "txt": {"tools": "", "servers": {"txt": {"command": txt_binary}}, "line": "The only tool you have is txt, which reads, searches and edits files."},
  "bash": {"tools": "Bash", "servers": {}, "line": "The only tool you have is Bash, so search and edit with grep, sed, awk, perl or Python as you see fit; shell edits are what I want here."},
}

prompt = """This is a benchmark run in a scratch copy of a codebase, so nothing here needs building, running or testing. {line} Make the change below, then reply with only: done

{task}
"""


def run(arm, task, repeat):
  """One agent session on a fresh copy of the snapshot."""
  folder = os.path.join(work, arm, task["id"], str(repeat))
  source = task.get("snapshot", snapshot_root)
  shutil.rmtree(folder, ignore_errors=True)
  os.makedirs(os.path.dirname(folder), exist_ok=True)
  # -c clones the files on APFS, so a copy costs almost nothing.
  subprocess.run(["cp", "-c", "-R", source, folder], check=True)

  with lock:
    if source not in trees:
      trees[source] = tree(source)

    snapshot = trees[source]
  servers = os.path.join(work, arm + ".json")

  with open(servers, "w") as file:
    json.dump({"mcpServers": arms[arm]["servers"]}, file)

  command = ["claude", "-p", "--permission-mode", "auto", "--model", "opus", "--effort", "medium", "--strict-mcp-config", "--mcp-config", servers, "--tools", arms[arm]["tools"], "--disallowedTools", "Bash(pkill:*)", "Bash(killall:*)", "--no-session-persistence", "--output-format", "stream-json", "--verbose"]
  started = time.time()
  finished = subprocess.run(command, input=prompt.format(line=arms[arm]["line"], task=task["prompt"]), cwd=folder, capture_output=True, text=True)
  stream = os.path.join(work, "streams", arm, task["id"], f"{repeat}.jsonl")
  os.makedirs(os.path.dirname(stream), exist_ok=True)

  with open(stream, "w") as file:
    file.write(finished.stdout)

  events = [json.loads(line) for line in finished.stdout.splitlines() if line.startswith("{")]
  final = next((event for event in events if event.get("type") == "result"), {})
  calls = [block for event in events if event.get("type") == "assistant" for block in event["message"]["content"] if block.get("type") == "tool_use"]
  usage = final.get("usage", {})
  correct, wrong = verdict(task, snapshot, folder)
  result = {
    "arm": arm, "task": task["id"], "repeat": repeat, "correct": correct, "wrong": wrong[:10], "model": next((event["message"].get("model") for event in events if event.get("type") == "assistant"), None),
    "seconds": final.get("duration_ms", (time.time() - started) * 1000) / 1000, "turns": final.get("num_turns"), "calls": len(calls),
    "output_tokens": usage.get("output_tokens"), "input_tokens": sum(usage.get(key, 0) for key in ("input_tokens", "cache_creation_input_tokens", "cache_read_input_tokens")),
    "said": str(final.get("result", finished.stderr))[:200], "tools": [json.dumps(call["input"], ensure_ascii=False)[:400] for call in calls],
  }

  with lock:
    with open(results_path, "a") as file:
      file.write(json.dumps(result, ensure_ascii=False) + "\n")

    print(f"{arm} {task['id']} #{repeat}: {'right' if correct else 'WRONG'}, {result['seconds']:.0f} s, {result['calls']} calls", flush=True)


os.makedirs(work, exist_ok=True)
done = set()

if os.path.exists(results_path):
  done = {(result["arm"], result["task"], result["repeat"]) for result in map(json.loads, open(results_path))}

for repeat in range(repeats):
  for task in tasks:
    if wanted and task["id"] not in wanted:
      continue

    # Both arms of a task run at once, so a slow spell at the API slows them alike.
    threads = [threading.Thread(target=run, args=(arm, task, repeat)) for arm in arms if (arm, task["id"], repeat) not in done]

    for thread in threads:
      thread.start()

    for thread in threads:
      thread.join()
