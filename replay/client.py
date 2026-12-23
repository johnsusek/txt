"""A minimal MCP client over stdio that times each tool call."""
import json
import subprocess
import time


def request(session, method, params):
  session["id"] += 1
  message = {"jsonrpc": "2.0", "id": session["id"], "method": method, "params": params}
  session["server"].stdin.write((json.dumps(message) + "\n").encode())
  session["server"].stdin.flush()

  # Servers may send notifications between replies, and those carry no matching id.
  while True:
    line = session["server"].stdout.readline()

    if not line:
      raise RuntimeError(f"server exited during {method}")

    reply = json.loads(line)

    if reply.get("id") == session["id"]:
      return reply


def start(command):
  server = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
  session = {"server": server, "id": 0}
  request(session, "initialize", {"protocolVersion": "2025-11-25", "capabilities": {}, "clientInfo": {"name": "replay", "version": "1"}})
  server.stdin.write(b'{"jsonrpc":"2.0","method":"notifications/initialized"}\n')
  server.stdin.flush()
  return session


def size(value, prefix):
  """How many characters a model writes or reads for a value, with the replay folder taken off its paths."""
  text = value if isinstance(value, str) else json.dumps(value, ensure_ascii=False)
  return len(text.replace(prefix, ""))


def call(session, name, arguments, prefix):
  started = time.perf_counter()
  reply = request(session, "tools/call", {"name": name, "arguments": arguments})
  seconds = time.perf_counter() - started
  result = reply.get("result", {})
  text = "".join(block.get("text", "") for block in result.get("content", []))

  if "error" in reply:
    text = reply["error"].get("message", "")

  failed = "error" in reply or result.get("isError", False)
  return {"text": text, "failed": failed, "seconds": seconds, "sent": size(arguments, prefix), "received": size(text, prefix), "calls": 1}


def total(steps):
  """One edit's cost over the calls it took."""
  return {key: sum(step[key] for step in steps) for key in ("seconds", "sent", "received", "calls")} | {"failed": any(step["failed"] for step in steps)}
