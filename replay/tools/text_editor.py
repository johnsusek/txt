"""Replays an edit through tumf/mcp-text-editor: a get for the hashes, then a patch, then a delete if lines go without replacement."""
import json

from client import call, total
from hunks import groups


def plan(hunks, range_hash):
  """The ranges to get, the patches and the deletions for an edit. range_hash gives the hash to send for old lines start to end."""
  runs = list(groups(hunks))

  # A range hash only counts for the exact range it was read with, so the get asks for each run's lines. An insertion needs the file hash alone.
  ranges = [{"start": start, "end": start + len(removed) - 1} for start, removed, _, _ in runs if removed]
  patches = []
  deletions = []
  shift = 0

  for start, removed, added, _ in runs:
    end = start + len(removed) - 1
    # Contents end in a newline of their own, or a blank last line would be taken for it.
    contents = "\n".join(added) + "\n"

    if not added:
      # The delete runs after the patch, so its lines sit where the patches above them left them. Other deletions in the same call move nothing.
      deletions.append({"start": start + shift, "end": end + shift, "range_hash": range_hash(start, end)})
      continue

    patches.append({"start": start, "end": max(end, start), "contents": contents, "range_hash": range_hash(start, end) if removed else ""})
    shift += len(added) - len(removed)

  return ranges or [{"start": 1, "end": 1}], patches, deletions


def read(session, path, prefix):
  return call(session, "get_text_file_contents", {"files": [{"file_path": path, "ranges": [{"start": 1, "end": None}]}]}, prefix)


def run(session, edit, path, prefix):
  ranges, _, _ = plan(edit["hunks"], lambda start, end: "")
  steps = [call(session, "get_text_file_contents", {"files": [{"file_path": path, "ranges": ranges}]}, prefix)]

  if steps[0]["failed"]:
    return total(steps)

  got = json.loads(steps[0]["text"])[path]
  hashes = {(found["start"], found["end"]): found["range_hash"] for found in got["ranges"]}
  file_hash = got["file_hash"]
  _, patches, deletions = plan(edit["hunks"], lambda start, end: hashes.get((start, end), ""))

  if patches:
    steps.append(call(session, "patch_text_file_contents", {"file_path": path, "file_hash": file_hash, "patches": patches}, prefix))

    if steps[-1]["failed"] or json.loads(steps[-1]["text"]).get("result") != "ok":
      steps[-1]["failed"] = True
      return total(steps)

    file_hash = json.loads(steps[-1]["text"])["file_hash"]

  if deletions:
    steps.append(call(session, "delete_text_file_contents", {"file_path": path, "file_hash": file_hash, "ranges": deletions}, prefix))

  return total(steps)


def live(items, server):
  """The calls for a live session, with placeholders where the agent has to carry a hash over from an earlier result."""
  timed = {}

  for index, edit, path in items:
    ranges, patches, deletions = plan(edit["hunks"], lambda start, end: f"<range_hash the get gave for lines {start}-{end}>")
    steps = [{"tool": f"mcp__{server}__get_text_file_contents", "arguments": {"files": [{"file_path": path, "ranges": ranges}]}}]
    file_hash = "<file_hash from the get>"

    if patches:
      steps.append({"tool": f"mcp__{server}__patch_text_file_contents", "arguments": {"file_path": path, "file_hash": file_hash, "patches": patches}})
      file_hash = "<file_hash from the patch result>"

    if deletions:
      steps.append({"tool": f"mcp__{server}__delete_text_file_contents", "arguments": {"file_path": path, "file_hash": file_hash, "ranges": deletions}})

    timed[index] = steps

  return [], timed
