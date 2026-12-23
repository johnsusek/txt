"""The Claude Code Edit tool's calls for a live session: a short Read of each file, which Edit asks for, then an Edit per edit."""


def live(items):
  setup = [{"tool": "Read", "arguments": {"file_path": path, "limit": 3}} for _, _, path in items]
  timed = {}

  for index, edit, path in items:
    arguments = {"file_path": path, "old_string": edit["old"], "new_string": edit["new"]}

    if edit["replaceAll"]:
      arguments["replace_all"] = True

    timed[index] = [{"tool": "Edit", "arguments": arguments}]

  return setup, timed
