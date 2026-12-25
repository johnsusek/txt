#!/bin/bash
# Runs the golden cases, then the shell checks unless CASE picks cases.
cd "$(dirname "$0")" || exit 2
bash golden.sh
golden=$?
[ -n "${CASE:-}" ] && exit "$golden"
bash shell.sh && exit "$golden"
