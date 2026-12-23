"""Decides whether a task's work folder holds a right answer, by comparing it with the snapshot."""
import os
import re


def tree(root):
  """Every file under a folder as path to text, git's own folder left out."""
  files = {}

  for folder, folders, names in os.walk(root):
    folders[:] = [name for name in folders if name != ".git"]

    for name in names:
      path = os.path.join(folder, name)

      with open(path, newline="", errors="replace") as file:
        files[os.path.relpath(path, root)] = file.read()

  return files


def expected(snapshot, replacements):
  """The snapshot after a task's replacements. Each applies under a path prefix, and an empty prefix means every Swift file."""
  files = dict(snapshot)

  for prefix, pattern, replacement in replacements:
    for path in files:
      if path.startswith(prefix) and (prefix or path.endswith(".swift")):
        files[path] = re.sub(pattern, replacement, files[path])

  return files


def verdict(task, snapshot, work):
  """Whether the work folder is right, with the paths that differ from what the task allows."""
  files = tree(work)
  changed = sorted(path for path in set(files) | set(snapshot) if files.get(path) != snapshot.get(path))

  if "replace" in task or "edits" in task:
    wanted = expected(snapshot, task["replace"]) if "replace" in task else dict(snapshot)

    # A mined task's edits are literal and apply in the order they were recorded.
    for path, old, new in task.get("edits", []):
      wanted[path] = wanted[path].replace(old, new)

    wrong = sorted(path for path in set(files) | set(wanted) if files.get(path) != wanted.get(path))
    return not wrong, wrong

  stray = [path for path in changed if path not in task["files"]]
  return not stray and all(path in files for path in task["files"]) and task["check"](files), stray
