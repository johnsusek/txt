"""Turns Python heredoc edits recorded in Claude Code transcripts into benchmark tasks.

Usage: mine.py TRANSCRIPTS REPO WORK [COUNT] [SEED]
TRANSCRIPTS is a project's folder under ~/.claude/projects and REPO the git repo its sessions worked in. Each chosen edit gets a snapshot of the commit it applies to under WORK/snapshots, and WORK/tasks.json lists the tasks for run.py. Both hold the repo's source, so WORK stays out of this repo.

Nothing recorded is executed. A script is read as a syntax tree and kept only when every statement is one this file understands: constant strings, a file read, literal replace calls, a helper that does those, asserts, prints and the write back."""
import ast
import glob
import json
import os
import random
import re
import subprocess
import sys

transcripts, repo, work = [os.path.realpath(path) for path in sys.argv[1:4]]
count = int(sys.argv[4]) if len(sys.argv) > 4 else 12
random.seed(int(sys.argv[5]) if len(sys.argv) > 5 else 1)


def text_of(node, constants):
  """The string a node stands for, or None when it is not a constant string, a name bound to one, or a sum of those."""
  if isinstance(node, ast.Constant) and isinstance(node.value, str):
    return node.value

  if isinstance(node, ast.Name):
    return constants.get(node.id)

  if isinstance(node, ast.BinOp) and isinstance(node.op, ast.Add):
    left, right = text_of(node.left, constants), text_of(node.right, constants)
    return None if left is None or right is None else left + right

  return None


def called(node, name):
  return isinstance(node, ast.Call) and ((isinstance(node.func, ast.Name) and node.func.id == name) or (isinstance(node.func, ast.Attribute) and node.func.attr == name))


def path_read(node, constants, paths):
  """The path of the file a node reads whole: open(p).read(), Path(p).read_text() or p.read_text() for a p made by Path()."""
  if not called(node, "read") and not called(node, "read_text"):
    return None

  source = node.func.value

  if isinstance(source, ast.Name):
    return paths.get(source.id)

  if (called(source, "open") or called(source, "Path")) and source.args:
    return text_of(source.args[0], constants)

  return None


def replaces(node, constants):
  """For s.replace(a, b).replace(c, d): the name s and the pairs in the order they apply. None for anything else."""
  if isinstance(node, ast.Name):
    return node.id, []

  if not called(node, "replace") or isinstance(node.func, ast.Name) or len(node.args) not in (2, 3):
    return None

  inner = replaces(node.func.value, constants)
  old, new = text_of(node.args[0], constants), text_of(node.args[1], constants)

  if inner is None or not old or new is None:
    return None

  return inner[0], inner[1] + [(old, new)]


def helper(node):
  """For a def that reads a file, replaces one string in it and writes it back: which arguments are the path, the old text and the new."""
  names = [argument.arg for argument in node.args.args]
  found = {}

  for inner in ast.walk(node):
    if called(inner, "replace") and len(inner.args) >= 2 and all(isinstance(argument, ast.Name) and argument.id in names for argument in inner.args[:2]):
      found["old"], found["new"] = names.index(inner.args[0].id), names.index(inner.args[1].id)

    if (called(inner, "open") or called(inner, "Path")) and inner.args and isinstance(inner.args[0], ast.Name) and inner.args[0].id in names:
      found["path"] = names.index(inner.args[0].id)

    # A helper that loops, substitutes by regex or runs something does more than this file can follow.
    if isinstance(inner, (ast.For, ast.While)) or called(inner, "sub") or called(inner, "run"):
      return None

  return found if len(found) == 3 else None


def edits_in(source):
  """The (path, old, new) edits a script makes, in order, or None when any statement falls outside what is understood."""
  try:
    tree = ast.parse(source)
  except SyntaxError:
    return None

  constants, paths, contents, helpers, edits = {}, {}, {}, {}, []

  for node in tree.body:
    if isinstance(node, (ast.Import, ast.ImportFrom, ast.Assert)):
      continue

    if isinstance(node, ast.FunctionDef):
      helpers[node.name] = helper(node)

      if helpers[node.name] is None:
        return None

      continue

    if isinstance(node, ast.Assign) and len(node.targets) == 1 and isinstance(node.targets[0], ast.Name):
      name = node.targets[0].id
      text = text_of(node.value, constants)
      read = path_read(node.value, constants, paths)
      chain = replaces(node.value, constants)

      if text is not None:
        constants[name] = text
      elif called(node.value, "Path") and node.value.args and text_of(node.value.args[0], constants):
        paths[name] = text_of(node.value.args[0], constants)
      elif read:
        contents[name] = read
      elif chain and chain[0] in contents and chain[1]:
        contents[name] = contents[chain[0]]
        edits += [(contents[name], old, new) for old, new in chain[1]]
      else:
        return None

      continue

    if isinstance(node, ast.Expr) and isinstance(node.value, ast.Call):
      call = node.value

      if isinstance(call.func, ast.Name) and call.func.id in helpers:
        places = helpers[call.func.id]

        if call.keywords or len(call.args) <= max(places.values()):
          return None

        path, old, new = [text_of(call.args[places[key]], constants) for key in ("path", "old", "new")]

        if not path or not old or new is None:
          return None

        edits.append((path, old, new))
        continue

      if called(call, "print") or called(call, "write") or called(call, "write_text"):
        continue

    return None

  return edits or None


def recorded():
  """Every python3 heredoc a session ran as the whole start of a Bash call, once each: (timestamp, cwd, script)."""
  seen = set()

  for path in sorted(glob.glob(os.path.join(transcripts, "*.jsonl"))):
    for line in open(path, errors="replace"):
      if "python3 - <<" not in line:
        continue

      try:
        record = json.loads(line)
      except json.JSONDecodeError:
        continue

      content = record.get("message", {}).get("content")

      if record.get("type") != "assistant" or not isinstance(content, list):
        continue

      for block in content:
        command = block.get("input", {}).get("command", "") if block.get("type") == "tool_use" and block.get("name") == "Bash" else ""
        script = re.match(r"python3 - <<\s*'?(\w+)'?\n(.*?)\n\1(\n|$)", command, re.S)

        if script and block["id"] not in seen:
          seen.add(block["id"])
          yield record.get("timestamp"), record.get("cwd") or "", script.group(2)


def git(*arguments):
  return subprocess.run(["git", "-C", repo, *arguments], capture_output=True, text=True, errors="replace")


def applied(commit, edits):
  """The files after the edits, given a commit they all apply to with each old text there exactly once. None for any other commit."""
  files = {}

  for path, old, new in edits:
    if path not in files:
      shown = git("show", f"{commit}:{path}")

      if shown.returncode != 0:
        return None

      files[path] = shown.stdout

    if files[path].count(old) != 1:
      return None

    files[path] = files[path].replace(old, new)

  return files


def fence(text):
  marks = "~~~~" if "~~~~" not in text else "~~~~~~~~"
  return f"{marks}\n{text}\n{marks}" if not text.endswith("\n") else f"{marks}\n{text}{marks}"


def prompt_for(edits):
  parts = ["Make these changes exactly, keeping the indentation shown. Change nothing else."]

  for path, old, new in edits:
    if new:
      parts.append(f"In `{path}`, replace this:\n{fence(old)}\nwith this:\n{fence(new)}")
    else:
      parts.append(f"In `{path}`, remove this:\n{fence(old)}")

  return "\n\n".join(parts)


candidates = []

for stamp, cwd, script in recorded():
  edits = edits_in(script)

  if not edits or not stamp:
    continue

  edits = [(os.path.relpath(os.path.join(cwd, path), cwd), old, new) for path, old, new in edits]
  size = sum(len(old) + len(new) for _, old, new in edits)
  lines = max(max(old.count("\n"), new.count("\n")) for _, old, new in edits)

  # A prompt shows a block the same with or without its last newline, so an edit that adds or drops one there could not be stated.
  unclear = any(old.endswith("\n") != new.endswith("\n") and not (new == "" and old.endswith("\n")) for _, old, new in edits)

  # Kept: edits a one-line sed could not have made, small enough to state in a prompt.
  if unclear or any(path.startswith("..") for path, _, _ in edits) or lines < 2 or not 300 <= size <= 6000:
    continue

  candidates.append((stamp, edits))

random.shuffle(candidates)
print(f"{len(candidates)} multi-line edits understood", flush=True)
tasks = []
kinds = {"one block": 0, "several blocks": 0, "several files": 0}

for stamp, edits in candidates:
  kind = "several files" if len({path for path, _, _ in edits}) > 1 else "several blocks" if len(edits) > 1 else "one block"

  # A third of the tasks from each kind, so the set is not all one shape.
  if kinds[kind] >= -(-count // 3) or len(tasks) >= count:
    continue

  for commit in git("rev-list", "-n", "25", f"--before={stamp}", "HEAD").stdout.split():
    if applied(commit, edits) is None:
      continue

    snapshot = os.path.join(work, "snapshots", commit[:10])

    if not os.path.exists(snapshot):
      os.makedirs(snapshot)
      archive = subprocess.Popen(["git", "-C", repo, "archive", commit], stdout=subprocess.PIPE)
      subprocess.run(["tar", "-x", "-C", snapshot], stdin=archive.stdout, check=True)

      # A snapshot's own agent instructions would steer the benchmark's agents.
      for name in ("AGENTS.md", "CLAUDE.md", ".claude"):
        subprocess.run(["rm", "-rf", os.path.join(snapshot, name)])

      for arguments in (["init", "-q"], ["add", "-A"], ["-c", "user.name=snapshot", "-c", "user.email=snapshot@localhost", "commit", "-qm", "snapshot"]):
        subprocess.run(["git", "-C", snapshot, *arguments], check=True)

    kinds[kind] += 1
    tasks.append({"id": f"{kind.replace(' ', '-')}-{kinds[kind]}", "kind": kind, "stamp": stamp, "commit": commit, "snapshot": snapshot, "edits": edits, "prompt": prompt_for(edits)})
    print(f"{tasks[-1]['id']}: {stamp[:16]} at {commit[:10]}, {len(edits)} edits in {len({path for path, _, _ in edits})} files", flush=True)
    break

os.makedirs(work, exist_ok=True)

with open(os.path.join(work, "tasks.json"), "w") as file:
  json.dump(tasks, file, indent=1, ensure_ascii=False)

print(f"{len(tasks)} tasks written to {os.path.join(work, 'tasks.json')}")
