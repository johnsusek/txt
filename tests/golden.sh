#!/bin/bash
# Runs each case in tests/cases against a txt server of its own, started in an empty folder, and compares replies and files.
# UPDATE=1 rewrites each case's reply, error and want sections from what the server did. CASE=edit/range runs the cases under that path.
#
# A case is text above its first header, then sections that each start with a "-- HEAD --" line and run in order:
#   file PATH [hex]   write the lines below to PATH, each with a line break, or the bytes of the hex below
#   dir PATH          make a folder
#   sh                run the lines below in bash -e in the case's folder
#   call [as NAME]    call the tool with the lines below as its spec, under the case's key, a second key named NAME, or none
#   block             one more spec block for the call above
#   reply / error     the call's whole text, and whether it failed
#   want PATH [hex]   PATH holds exactly the lines below, or the bytes of the hex below
#   gone PATH         nothing is at PATH
set -u
tool="${TXT:-$(cd "$(dirname "$0")/.." && pwd)/build/txt}"
cases="$(cd "$(dirname "$0")" && pwd)/cases"

# Sends one JSON-RPC message and leaves the line that answers it in $reply.
send() {
  printf '%s\n' "$1" >&3
  IFS= read -r reply <&4
}

# Calls the tool with the spec blocks after the key, an empty key sending none, and leaves its text in $text and whether it failed in $failed.
call() {
  local key="$1"
  shift
  send "$(jq -cn --arg key "$key" '{jsonrpc: "2.0", id: 1, method: "tools/call", params: {name: "tool", arguments: ({spec: $ARGS.positional} + if $key == "" then {} else {key: $key} end)}}' --args "$@")"
  text=$(jq -j '.result.content[0].text // .error.message' <<< "$reply"; printf x)
  text=${text%x}
  failed=$(jq -r 'if .result then .result.isError else true end' <<< "$reply")
}

# Leaves the key named $1 in $key, asking the server for a new one the first time a case uses that name.
key_for() {
  key=""
  [ "$1" == none ] && return
  local name="key_$1"

  if [ -z "${!name:-}" ]; then
    call "" "@@ read $work/seed.txt"
    printf -v "$name" '%s' "${text#key }"
    printf -v "$name" '%s' "${!name%%$'\n'*}"
  fi

  key="${!name}"
}

failures=0

fail() {
  echo "FAIL $name: $1"
  [ $# -gt 1 ] && diff <(printf '%s\n' "$2") <(printf '%s\n' "$3") | head -20
  failures=$((failures + 1))
}

run_case() {
  file="$1"
  name="${file#"$cases"/}"
  name="${name%.txt}"
  work="$(mktemp -d)"
  files="$work/files"
  mkdir "$files"
  printf 'seed\n' > "$work/seed.txt"
  mkfifo "$work/requests" "$work/replies"
  (cd "$files" && exec "$tool") < "$work/requests" > "$work/replies" &
  exec 3> "$work/requests" 4< "$work/replies"

  # Section 0 is the text above the first header. Each body keeps a line break after every line, so an empty body has no lines.
  heads=("")
  bodies=("")
  local count=0 line

  while IFS= read -r line || [ -n "$line" ]; do
    if [[ $line =~ ^--\ (.+)\ --$ ]]; then
      count=$((count + 1))
      heads[count]="${BASH_REMATCH[1]}"
      bodies[count]=""
      continue
    fi

    bodies[count]+="$line"$'\n'
  done < "$file"

  out="${bodies[0]}"
  local index=1 head kind rest body value blocks

  while [ "$index" -le "$count" ]; do
    head="${heads[index]}"
    kind="${head%% *}"
    rest="${head#"$kind"}"
    rest="${rest# }"
    body="${bodies[index]}"
    value="${body%$'\n'}"
    out+="-- $head --"$'\n'

    case "$kind" in
      file)
        out+="$body"

        if [[ $rest == *" hex" ]]; then
          rest="${rest% hex}"
          mkdir -p "$(dirname "$files/$rest")"
          printf '%s' "$value" | xxd -r -p > "$files/$rest"
        else
          mkdir -p "$(dirname "$files/$rest")"
          printf '%s' "$body" > "$files/$rest"
        fi
        ;;
      dir)
        out+="$body"
        mkdir -p "$files/$rest"
        ;;
      sh)
        out+="$body"
        (cd "$files" && bash -ec "$body") || fail "sh section $index exited $?"
        ;;
      call)
        out+="$body"
        local who="${rest#as }"
        key_for "${who:-main}"
        blocks=("$value")

        while [ $((index + 1)) -le "$count" ] && [ "${heads[index + 1]}" == block ]; do
          index=$((index + 1))
          out+="-- block --"$'\n'"${bodies[index]}"
          blocks+=("${bodies[index]%$'\n'}")
        done

        call "$key" "${blocks[@]}"
        [[ $text == "key "* ]] && text="key KEY"$'\n'"${text#*$'\n'}"
        text="${text//"$files"/.}"
        expected="reply"
        [ "$failed" == true ] && expected="error"

        if [ $((index + 1)) -le "$count" ] && [[ ${heads[index + 1]} == reply || ${heads[index + 1]} == error ]]; then
          index=$((index + 1))
          value="${bodies[index]%$'\n'}"
          [ "${UPDATE:-}" != 1 ] && [ "${heads[index]}" != "$expected" ] && fail "section $index wants $expected, not ${heads[index]}"
          [ "${UPDATE:-}" != 1 ] && [ "$value" != "$text" ] && fail "section $index ($expected)" "$value" "$text"
        else
          [ "${UPDATE:-}" != 1 ] && fail "call at section $index has no reply or error after it"
        fi

        out+="-- $expected --"$'\n'"$text"$'\n'
        ;;
      want)
        local hex=""

        if [[ $rest == *" hex" ]]; then
          rest="${rest% hex}"
          hex=1
        fi

        if [ ! -f "$files/$rest" ]; then
          fail "section $index: $rest is missing"
          out+="$body"
        elif [ -n "$hex" ]; then
          local actual
          actual=$(xxd -p "$files/$rest" | tr -d '\n')
          [ "${UPDATE:-}" != 1 ] && [ "$(tr -d ' \n' <<< "$value")" != "$actual" ] && fail "section $index ($head)" "$value" "$actual"
          out+="$actual"$'\n'
        else
          local actual
          actual=$(cat "$files/$rest"; printf x)
          actual="${actual%x}"
          [ "${UPDATE:-}" != 1 ] && [ "$body" != "$actual" ] && fail "section $index ($head)" "$body" "$actual"
          out+="$actual"
        fi
        ;;
      gone)
        out+="$body"
        { [ -e "$files/$rest" ] || [ -L "$files/$rest" ]; } && fail "section $index: $rest exists"
        ;;
      *)
        out+="$body"
        fail "section $index: unknown section \"$head\""
        ;;
    esac

    index=$((index + 1))
  done

  exec 3>&-
  wait
  exec 4<&-
  rm -rf "$work"
  [ "${UPDATE:-}" == 1 ] && printf '%s' "$out" > "$file"
  [ "$failures" -eq 0 ]
}

# A server that dies would kill the case on its next write, so writes fail instead, and each case that runs to its end says so.
if [ "${1:-}" == --one ]; then
  trap '' PIPE
  run_case "$2"
  status=$?
  echo "finished"
  exit "$status"
fi

jobs=$(sysctl -n hw.ncpu 2> /dev/null || nproc)
results=$(find "$cases/${CASE:-}" -name '*.txt' 2> /dev/null | sort)
[ -n "${CASE:-}" ] && [ -f "$cases/$CASE.txt" ] && results="$cases/$CASE.txt"
total=$(grep -c . <<< "$results")
[ "$total" -eq 0 ] && { echo "no cases under tests/cases/${CASE:-}"; exit 1; }
report=$(TXT="$tool" xargs -P "$jobs" -I{} bash "$0" --one {} <<< "$results")
finished=$(grep -c '^finished$' <<< "$report")
report=$(grep -v '^finished$' <<< "$report")
[ -n "$report" ] && echo "$report"
failed=$(grep -c '^FAIL' <<< "$report")
echo "$total cases, $failed failures"
[ "$finished" -lt "$total" ] && echo "$((total - finished)) cases did not finish"
[ "$failed" -eq 0 ] && [ "$finished" -eq "$total" ]
