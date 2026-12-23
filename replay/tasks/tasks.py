"""The tasks an agent gets in the task benchmark, written for a snapshot of the Theseus repo, each with what a right answer looks like.

A task with "replace" is right when the tree equals the snapshot after those regex replacements. A task with "check" is right when its function passes and no file outside "files" changed."""
import re

core = "Packages/TheseusKit/Sources/TheseusCore/"
app = "Packages/TheseusKit/Sources/TheseusApp/"
names = core + "Prompt/PickNames.swift"
shortcodes = core + "Prompt/Shortcodes.swift"
requests = core + "Sidebar/SessionRequests.swift"
project_list = core + "Projects/ProjectList.swift"
project_tests = "Packages/TheseusKit/Tests/TheseusCoreTests/ProjectListTests.swift"
usage = "Packages/TheseusKit/Sources/Usage/"
effort_name = 'public func effortName(_ level: String) -> String {\n  level == "xhigh" ? String(localized: .effortExtraHigh) : level.capitalized\n}\n'


def permission_source(files):
  declared = "func answerPermission(_ request: PermissionRequest, allow: Bool, source: String)" in files[requests]
  calls = sum(len(re.findall(r"\.answerPermission\(", text)) for text in files.values())
  sourced = sum(len(re.findall(r'\.answerPermission\([^\n]*source: "user"', text)) for text in files.values())
  return declared and calls == 7 and sourced == 7


def folder_label(files):
  unlabeled = sum(len(re.findall(r"listsProjectFolder\((?!at[ :])", text)) for text in files.values())
  return "func listsProjectFolder(at folder: URL)" in files[project_list] and files[project_tests].count("listsProjectFolder(at: ") == 5 and unlabeled == 0


def moved_function(files):
  kept = "func switchBackTitle" in files[names] and "func modeName" in files[names]
  return kept and "func effortName" not in files[names] and effort_name in files[shortcodes]


def extracted_function(files):
  declared = "public func effortInitial(_ level: String) -> String" in files[names] and "effortName(level).prefix(1).lowercased()" in files[names]
  return declared and effort_name in files[names] and "let initial = effortInitial(level)" in files[shortcodes] and "effortName(level)" not in files[shortcodes]


tasks = [
  {"id": "rename-function", "prompt": "Rename the function `copyToPasteboard` to `copyText`, at its declaration and everywhere it is called.",
   "replace": [("", r"\bcopyToPasteboard\b", "copyText")]},
  {"id": "rename-method", "prompt": "Rename `EnglishMarkers.isInterruption` to `isInterruptionMarker`. Update its callers and its tests, and leave the JSON fixtures that mention the name as they are.",
   "replace": [("", r"\bisInterruption\b", "isInterruptionMarker")]},
  {"id": "rename-with-tests", "prompt": "Rename the function `activityLine` to `activitySummary` across the sources and the tests.",
   "replace": [("", r"\bactivityLine\b", "activitySummary")]},
  {"id": "add-parameter", "prompt": "`answerPermission(_:allow:)` in SessionRequests.swift needs to know who answered. Add a `source: String` parameter after `allow`, and pass `source: \"user\"` at every call site. The function body does not need to use it yet.",
   "check": permission_source, "files": [requests, app + "Projects/ProjectsCommands.swift", app + "Projects/ProjectsWindowController.swift", app + "Notifications/RequestNotifications.swift", app + "Conversation/HistoryPageController.swift"]},
  {"id": "argument-label", "prompt": "Change `listsProjectFolder(_ folder: URL)` to take a labelled argument: `listsProjectFolder(at folder: URL)`. Update every call that passes an argument. Places that pass the function itself as a value can stay as they are.",
   "check": folder_label, "files": [project_list, project_tests, app + "Settings/Config/ConfigPane.swift", app + "Projects/ProjectsWindowController.swift", app + "Projects/Panes/ProjectsSearchPane.swift", app + "Window/ProjectWindowController.swift", app + "Window/WindowRegistry.swift"]},
  {"id": "symbol-everywhere", "prompt": "Warnings are drawn with the SF Symbol `exclamationmark.triangle` in several places. Switch every one of them to `exclamationmark.triangle.fill`.",
   "replace": [("", r"exclamationmark\.triangle(?![.\w])", "exclamationmark.triangle.fill")]},
  {"id": "one-string", "prompt": "When the effort level changes, the app reports \"Effort set to High.\" Change the wording to \"Effort is now High.\" (for whatever the level is).",
   "replace": [("", r"Effort set to ", "Effort is now ")]},
  {"id": "platform-version", "prompt": "Raise the minimum macOS version from 26 to 27 wherever the project declares it: the build settings, the Swift package and the 0.1.0 release notes. Leave availability checks in the code alone.",
   "replace": [("project.yml", r'macOS: "26\.0"', 'macOS: "27.0"'), ("project.yml", r'MACOSX_DEPLOYMENT_TARGET: "26\.0"', 'MACOSX_DEPLOYMENT_TARGET: "27.0"'), ("Packages/TheseusKit/Package.swift", r"\.macOS\(\.v26\)", ".macOS(.v27)"), ("docs/releases/0.1.0.md", r"You need macOS 26 ", "You need macOS 27 ")]},
  {"id": "three-in-one-file", "prompt": "In the Settings window, make the sidebar's minimum thickness 210 and its maximum 300, and the content's minimum thickness 560.",
   "replace": [(app + "Settings/SettingsWindow.swift", r"sidebarItem\.minimumThickness = 200", "sidebarItem.minimumThickness = 210"), (app + "Settings/SettingsWindow.swift", r"sidebarItem\.maximumThickness = 280", "sidebarItem.maximumThickness = 300"), (app + "Settings/SettingsWindow.swift", r"content\.minimumThickness = 540", "content.minimumThickness = 560")]},
  {"id": "header-in-folder", "prompt": "Add the line `// Part of the Usage module.` as the first line of every Swift file in Packages/TheseusKit/Sources/Usage.",
   "replace": [(usage, r"\A", "// Part of the Usage module.\n")]},
  {"id": "move-function", "prompt": "Move the function `effortName` out of PickNames.swift and put it at the end of Shortcodes.swift, unchanged.",
   "check": moved_function, "files": [names, shortcodes]},
  {"id": "extract-function", "prompt": "Shortcodes.swift works out an effort level's initial inline, with `effortName(level).prefix(1).lowercased()`. Add `public func effortInitial(_ level: String) -> String` to PickNames.swift, right after `effortName`, returning that expression, and call it from Shortcodes.swift (`let initial = effortInitial(level)`).",
   "check": extracted_function, "files": [names, shortcodes]},
]
