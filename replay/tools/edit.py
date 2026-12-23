"""The Claude Code Edit tool's calls for a live session: a short Read of the file, which Edit asks for, then the Edit."""


def live(items):
  timed = {}

  for index, edit, path in items:
    arguments = {"file_path": path, "old_string": edit["old"], "new_string": edit["new"]}

    if edit["replaceAll"]:
      arguments["replace_all"] = True

    timed[index] = [{"tool": "Read", "arguments": {"file_path": path, "limit": 3}}, {"tool": "Edit", "arguments": arguments}]

  return timed
