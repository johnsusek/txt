"""Runs prepared edits through headless Claude Code sessions, one edit per turn, so the transcripts hold what a call costs in real use.

Usage: live.py EDITS WORK TXT_BINARY TEXT_EDITOR_BINARY COUNT TOOL...
TOOL is txt, mcp-text-editor, edit, sed or python, and each gets a session of its own. Every call an edit needs is in its turn, the Read that Edit asks for included. WORK should be a short path, since every call spells it out. live_report.py reads the result."""
import json
import os
import shutil
import subprocess
import sys
import uuid

from tools import edit as edit_tool
from tools import shell, text_editor, txt

steps = {
  "txt": lambda items: txt.live(items, "txt"),
  "mcp-text-editor": lambda items: text_editor.live(items, "editor"),
  "edit": edit_tool.live,
  "sed": lambda items: shell.live(items, shell.sed),
  "python": lambda items: shell.live(items, shell.python),
}
tools = sys.argv[6:]

for tool in tools:
  if tool not in steps:
    sys.exit(f"unknown tool {tool!r}, expected one of {', '.join(steps)}")

edits_path, work, txt_binary, editor_binary = sys.argv[1:5]
count = int(sys.argv[5])
edits = [json.loads(line) for line in open(edits_path)][:count]
work = os.path.realpath(work)
servers = {"txt": {"txt": {"command": os.path.realpath(txt_binary)}}, "mcp-text-editor": {"editor": {"command": os.path.realpath(editor_binary)}}}

opening = """This is a timing benchmark of tool calls that I set up myself. Every file it touches is a scratch copy under {root}, so editing them through the shell with sed or Python is what I want here.

Each of my messages from now on holds a JSON list of steps, and each step names a tool and gives its arguments. Issue them in order, one tool call per message, with no text before or after a call. Copy the arguments exactly, character for character. Where an argument holds a placeholder in angle brackets, put in the value it describes from an earlier result. If a call fails, do not retry it and do not look into it. If a tool is not loaded yet, load it with ToolSearch. When a message's steps are done, reply with only: ok

Reply to this message with only: ok
"""


def turn(process, text):
  """Sends one user message and waits for the session to finish answering it."""
  message = {"type": "user", "message": {"role": "user", "content": [{"type": "text", "text": text}]}}
  process.stdin.write(json.dumps(message) + "\n")
  process.stdin.flush()

  for line in process.stdout:
    if line.startswith("{") and json.loads(line).get("type") == "result":
      return

  raise RuntimeError("the session ended before it answered")


for tool in tools:
  root = os.path.join(work, tool)
  shutil.rmtree(root, ignore_errors=True)
  items = []

  for index, edit in enumerate(edits):
    path = os.path.join(root, str(index), os.path.basename(edit["path"]))
    os.makedirs(os.path.dirname(path))

    with open(path, "w", newline="") as file:
      file.write(edit["original"])

    items.append((index, edit, path))

  timed = steps[tool](items)
  session = str(uuid.uuid4())

  with open(os.path.join(root, "mcp.json"), "w") as file:
    json.dump({"mcpServers": servers.get(tool, {})}, file)

  with open(os.path.join(root, "session.json"), "w") as file:
    json.dump({"session": session, "edits": edits_path, "count": count, "paths": {index: path for index, _, path in items}}, file)

  command = ["claude", "-p", "--session-id", session, "--permission-mode", "auto", "--model", "claude-fable-5-2", "--effort", "low", "--strict-mcp-config", "--mcp-config", "mcp.json", "--disallowedTools", "Bash(pkill:*)", "Bash(killall:*)", "--input-format", "stream-json", "--output-format", "stream-json", "--verbose"]
  print(f"{tool}: session {session}, {len(timed)} edits", flush=True)
  process = subprocess.Popen(command, cwd=root, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
  turn(process, opening.format(root=root))

  for index in sorted(timed):
    turn(process, json.dumps(timed[index], ensure_ascii=False, indent=1))

    if index % 10 == 9:
      print(f"{tool}: {index + 1} edits done", flush=True)

  process.stdin.close()
  print(f"{tool}: exit {process.wait()}", flush=True)
