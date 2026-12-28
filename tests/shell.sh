#!/bin/bash
# The checks tests/cases can't hold: file flags, ACLs, modes, links and xattrs, path limits, keys read from replies, timing, other processes,
# CR in specs and raw JSON-RPC. Starts one txt server and sends it specs over small fixtures.
set -u
tool="${TXT:-$(cd "$(dirname "$0")/.." && pwd)/build/txt}"
live="$(cd "$(dirname "$0")/.." && pwd)/replay/live.py"
work="$(mktemp -d)"
pipes="$(mktemp -d)"
failures=0
cd "$work" || exit 2

# File flags, ACLs, extended attributes and stat differ between macOS and Linux, where chattr needs root.
if [ "$(uname)" = Darwin ]; then
  freeze() { chflags uchg "$1"; }
  thaw() { chflags nouchg "$1"; }
  refuse_replace() { chmod +a "everyone deny delete" "$1"; }
  allow_replace() { chmod -N "$1"; }
  mode() { stat -f %Lp "$1"; }
  links() { stat -f %l "$1"; }
  set_note() { xattr -w user.note "$2" "$1"; }
  note() { xattr -p user.note "$1"; }
else
  root=$([ "$(id -u)" = 0 ] || echo sudo)
  freeze() { $root chattr +i "$1"; }
  thaw() { $root chattr -i "$1"; }
  refuse_replace() { $root chattr +a "$1"; }
  allow_replace() { $root chattr -a "$1"; }
  mode() { stat -c %a "$1"; }
  links() { stat -c %h "$1"; }
  set_note() { setfattr -n user.note -v "$2" "$1"; }
  note() { getfattr --only-values -n user.note "$1"; }
fi

# One server answers the whole run, since it keeps every key's record of read lines in memory.
mkfifo "$pipes/requests" "$pipes/replies"
"$tool" < "$pipes/requests" > "$pipes/replies" &
server=$!
exec 3> "$pipes/requests" 4< "$pipes/replies"

# Sends one JSON-RPC message and leaves the line that answers it in $reply.
send() {
  printf '%s\n' "$1" >&3
  IFS= read -r reply <&4
}

# Runs a spec, the argument after the key or else standard input, under a key or with an empty one, and prints what the tool said.
# Fails if the tool marked its result as an error.
as() {
  local key="$1" spec="${2-$(cat)}"
  send "$(jq -cn --arg key "$key" --arg spec "$spec" '{jsonrpc: "2.0", id: 1, method: "tools/call", params: {name: "tool", arguments: ({spec: $spec} + if $key == "" then {} else {key: $key} end)}}')"
  jq -r '.result.content[0].text' <<< "$reply"
  [ "$(jq '.result.isError' <<< "$reply")" == "false" ]
}

# Every call below runs under one key, as one agent would, unless a test names another.
printf 'seed\n' > seed.txt
key=$(as "" '@@ read seed.txt' | head -1)
key=${key#key }

run() {
  as "$key" "$@"
}

# Writes the sample file and reads it, since a range edit needs its lines printed first.
fixture() {
  printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 0' '  var y = 0' '}' '' 'func main() {' '  print(Point())' '}' > "$1"
  run "@@ read $1" > /dev/null
}

# The line a refused call ends with when $1 of its $2 edits passed and are held.
held() {
  echo "nothing edited; $1 of $2 edits passed and are held: send \"@@ again\", then only the refused ones, corrected"
}

check() {
  [ "$2" == "$3" ] && return

  echo "FAIL $1"
  diff <(echo "$2") <(echo "$3") | head -20
  failures=$((failures + 1))
}

# An invalid benchmark tool must stop the whole list before cleanup. PATH keeps the real CLI out of reach.
python=$(command -v python3)
mkdir -p replay/txt saved
touch replay/txt/keep saved/keep

for invalid in ../saved "$work/saved" typo; do
  report=$(PATH="$pipes" "$python" -B "$live" /dev/null replay unused unused 1 txt "$invalid" 2>&1)
  check "invalid replay tool $invalid: status" 1 $?
  check "invalid replay tool $invalid: message" "unknown tool '$invalid', expected one of txt, mcp-text-editor, edit, sed, python" "$report"
  check "invalid replay tool $invalid: folders untouched" "replay/txt/keep saved/keep" "$(echo replay/txt/* saved/*)"
done

# Files that can't be written or replaced, where a call has to put back what it wrote.
fixture sample.swift
fixture untouched.swift
fixture one.swift
chmod 444 sample.swift
report=$(run <<'EOF'
@@ one.swift 1 import
import AppKit
@@ sample.swift 1 import
import AppKit
EOF
)
check "unwritable second file: status" 1 $?
check "unwritable second file: message" "sample.swift: cannot write" "$report"
check "unwritable second file: first file untouched" "$(cat untouched.swift)" "$(cat one.swift)"
chmod 644 sample.swift

freeze sample.swift
report=$(run <<'EOF'
@@ one.swift 1 import
import AppKit
@@ sample.swift 1 import
import AppKit
EOF
)
check "locked second file: status" 1 $?
check "locked second file: message" "sample.swift: cannot write" "$report"
check "locked second file: first file untouched" "$(cat untouched.swift)" "$(cat one.swift)"
thaw sample.swift
check "no temporary files left" "" "$(ls | grep '\.txt-')"

# A deny-delete ACL (macOS) or the append-only flag (Linux) lets the copy be written and refuses the rename over the original. On macOS the copy carries the same ACL.
fixture kept.swift
refuse_replace kept.swift
report=$(run <<'EOF'
@@ one.swift 1 import
import AppKit
@@ kept.swift 1 import
import AppKit
EOF
)
check "refused rename: status" 1 $?
check "refused rename: message" "kept.swift: cannot replace" "$report"
check "refused rename: first file put back" "$(cat untouched.swift)" "$(cat one.swift)"
check "refused rename: no temporary files left" "" "$(ls | grep '\.txt-')"

printf 'mine\n' > "bystander.txt.txt-$server-0"
printf 'old\n' > bystander.txt
run '@@ read bystander.txt' > /dev/null
run $'@@ bystander.txt 1 old\nnew' > /dev/null
check "an edit beside a file with its temporary's name" "new" "$(cat bystander.txt)"
check "a file with a temporary's name is left alone" "mine" "$(cat "bystander.txt.txt-$server-0")"
rm "bystander.txt.txt-$server-0"

printf 'one\n' > twin.txt
ln twin.txt twin2.txt
run '@@ read twin.txt' > /dev/null
report=$(run <<'EOF'
@@ twin.txt 1 one
two
@@ write added.txt
new
@@ one.swift 1 import
import AppKit
@@ kept.swift 1 import
import AppKit
EOF
)
check "refused rename after three files: message" "kept.swift: cannot replace" "$report"
check "refused rename after three files: hard link put back" "one 2" "$(cat twin2.txt) $(links twin.txt)"
check "refused rename after three files: new file removed" "" "$(ls added.txt 2> /dev/null)"
check "refused rename after three files: last file put back" "$(cat untouched.swift)" "$(cat one.swift)"
allow_replace kept.swift

# What an edit keeps of the file it replaces: its link, mode, extended attributes and hard links.
fixture real.swift
ln -s real.swift link.swift
chmod 755 real.swift
set_note real.swift kept
run > /dev/null <<'EOF'
@@ link.swift 1 import
import AppKit
EOF
check "symlink: still a link" "real.swift" "$(readlink link.swift)"
check "symlink: target edited" "import AppKit" "$(head -1 real.swift)"
check "mode kept" "755" "$(mode real.swift)"
check "extended attribute kept" "kept" "$(note real.swift)"

ln real.swift hard.swift
report=$(run <<'EOF'
@@ real.swift 2
// one
@@ hard.swift 3 struct
// two
EOF
)
check "one file under two hard links: status" 1 $?
check "one file under two hard links: message" "$(printf '%s\n' 'hard.swift names the same file as real.swift' "$(held 1 2)")" "$report"

run '@@ read hard.swift 1' > /dev/null
run > /dev/null <<'EOF'
@@ hard.swift 1 import
import SwiftUI
EOF
check "edit under one hard link: the other name shows it" "import SwiftUI" "$(head -1 real.swift)"
check "edit under one hard link: still one file" "2" "$(links real.swift)"

fixture shut.swift
freeze shut.swift
run > /dev/null <<'EOF'
@@ write fresh/deeper/new.txt
new
@@ shut.swift 1 import
import AppKit
EOF
check "a refused call removes the folders it made" "" "$(ls -d fresh 2>/dev/null)"
thaw shut.swift

# Root reads a file of mode 000, so this find can only fail for another user.
if [ "$(id -u)" != 0 ]; then
  mkdir -p partial/one partial/two
  printf 'alpha\n' > partial/one/x.txt
  printf 'alpha\n' > partial/two/y.txt
  printf 'alpha\n' > partial/two/locked.txt
  chmod 000 partial/two/locked.txt
  run $'@@ find partial/one\nalpha' > /dev/null
  run $'@@ find partial/two\nalpha' > /dev/null
  check "a find over a file it cannot read: status" 1 $?
  report=$(run $'@@ % *~\nalpha\nOMEGA')
  check "% after a find that failed: status" 1 $?
  check "% after a find that failed: message" "% needs a find before it, in this call or an earlier one under your key; the last one failed" "$report"
  check "% after a find that failed: the find before it is left alone" "alpha" "$(cat partial/one/x.txt)"
  chmod 644 partial/two/locked.txt
fi

# macOS and Linux take paths of different lengths and word the error differently.
mkdir abyss
long=$(printf 'd%.0s' {1..200})
(cd abyss && for depth in {1..25}; do mkdir "$long" && cd "$long" || exit; done)
report=$(run $'@@ find abyss\nx')
check "a find past the longest path: status" 1 $?
check "a find past the longest path: message" "abyss/...: cannot list: name too long" "$(sed -E 's|(/d{200})+:|/...:|; s/File ?name/name/' <<< "$report")"

# Keys the server mints, read back from its replies.
printf '%s\n' 'one' 'two' 'three' > shared.txt
mine=$(as "" '@@ read shared.txt' | head -1)
mine=${mine#key }
other=$(as "" '@@ read shared.txt' | head -1)
other=${other#key }
check "read without a key: each gets its own" "2" "$(printf '%s\n' "$mine" "$other" | sort -u | grep -c '^[a-z][a-z0-9][a-z0-9][a-z0-9]$')"

printf '%s\n' '{' 'x' '}' > braces.txt
report=$(as zzzz '@@ read braces.txt')
check "unknown key: status" 1 $?
check "unknown key: message" "unknown key zzzz: a read or find without a key prints a new one" "$report"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
report=$(as "" $'@@ hold.txt swap\none\n@@ with\nONE\n@@ swap\ntw0\n@@ with\nTWO\n@@ swap\nthree\n@@ with\nTHREE')
minted=$(sed -n 's/.* held under key \([a-z0-9]*\): .*/\1/p' <<< "$report")
check "held without a key names a key" "4" "${#minted}"
as "$minted" $'@@ again\n@@ hold.txt swap\ntwo\n@@ with\nTWO' > /dev/null
check "again under the key a refusal named" "$(printf '%s\n' 'ONE' 'TWO' 'THREE' 'four' 'five')" "$(cat hold.txt)"

# Four stars tried every way over a name of 200 characters take about 15 seconds.
mkdir -p stars
printf 'x\n' > "stars/$(printf 'a%.0s' {1..200})"
SECONDS=0
check "glob: many stars over a long name" 'stars/*a*a*a*a*q matches no file' "$(run '@@ find stars/*a*a*a*a*q')"
check "glob: many stars over a long name take no time" 1 $((SECONDS < 5))

head -c 1000000 /dev/zero | tr '\0' a > long.txt
echo >> long.txt
started=$SECONDS
report=$(run $'@@ find/ long.txt\na.*b')
check "find/ on a long line that lacks a later run: reply" 'no line holds "a.*b"' "$report"
check "find/ on a long line that lacks a later run: quick" 1 $((SECONDS - started < 5))

# Another process holds the folder lock for a second; an edit in that folder has to wait for it.
mkdir locked
printf '%s\n' 'a' 'b' > locked/held.txt
run '@@ read locked/held.txt' > /dev/null
perl -e 'use Fcntl ":flock"; open(my $folder, "<", "locked") or die; flock($folder, LOCK_EX) or die; open(my $held, ">", "held") and close($held); sleep 1; open(my $done, ">", "released") and close($done);' &
holder=$!

until [ -e held ]; do
  sleep 0.05
done

run $'@@ locked/held.txt 1 a\nx' > /dev/null
check "edit waits for the folder lock" "released" "$(ls released 2>/dev/null)"
check "edit after the lock" "$(printf '%s\n' x b)" "$(cat locked/held.txt)"
wait "$holder"

perl -e 'use Fcntl ":flock"; open(my $folder, "<", "locked") or die; exit(flock($folder, LOCK_EX | LOCK_NB) ? 0 : 1);'
check "the folder lock is let go once the call ends" 0 $?

# A server whose soft limit on open files is under the count of folders it locks has to lift it.
mkdir -p wide

for number in $(seq 1 120); do
  mkdir "wide/$number"
  printf 'alpha\n' > "wide/$number/file.txt"
done

call=$(jq -cn --arg spec $'@@ find wide\nalpha\n@@ % *~\nalpha\nomega' '{jsonrpc: "2.0", id: 1, method: "tools/call", params: {name: "tool", arguments: {spec: $spec}}}')
check "an edit in more folders than the soft limit on open files" false "$( (ulimit -S -n 64; "$tool" <<< "$call") | jq '.result.isError')"
check "an edit in more folders than the soft limit on open files: file" "omega" "$(cat wide/120/file.txt)"

printf 'a\r\nb\r\n' > crlfspec.txt
printf 'a\nb\n' > lfspec.txt
run $'@@ read crlfspec.txt\r\n@@ read lfspec.txt' > /dev/null
run $'@@ crlfspec.txt 1 a\r\nA\r\n@@ lfspec.txt 1 a\r\nA\r\n@@ swap\r\nb\r\n@@ with\r\nB' > /dev/null
check "a spec with CRLF line breaks writes none of its CRs to a CRLF file" "410d0a620d0a" "$(xxd -p crlfspec.txt)"
check "a spec with CRLF line breaks writes none of its CRs to an LF file, and its swaps match" "410a420a" "$(xxd -p lfspec.txt)"

send '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tool","arguments":{"spec":"@@ write escapes.txt\n😀\t\"\\ é"}}}'
check "JSON escapes in a spec reach the file as their characters" "$(printf '\xf0\x9f\x98\x80\t"\\ \xc3\xa9')" "$(cat escapes.txt)"

send '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tool","arguments":{"spec":["@@ read seed.txt"]}}}'
check "a spec that is no string" '["spec has to be a string, and so does key if there is one",true]' "$(jq -c '[.result.content[0].text, .result.isError]' <<< "$reply")"

version='"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}'

send '{"jsonrpc":"2.0","id":"probe","method":"server/discover","params":{'"$version"'}}'
check "discover" '["probe","complete",["2026-07-28"],{},"txt"]' "$(jq -c '[.id, .result.resultType, .result.supportedVersions, .result.capabilities.tools, .result._meta["io.modelcontextprotocol/serverInfo"].name]' <<< "$reply")"
check "discover sends instructions" "true" "$(jq -r '.result.instructions | startswith("txt reads")' <<< "$reply")"

send '{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{'"$version"'}}'
check "tools/list from a request that names its version" '["tool",["spec"],"complete",3600000,"public"]' "$(jq -c '[.result.tools[0].name, .result.tools[0].inputSchema.required, .result.resultType, .result.ttlMs, .result.cacheScope]' <<< "$reply")"
# Claude Code cuts a description past 4096 characters when the tool loads without a tool search.
check "the description fits what a client shows whole" "true" "$(jq -r '.result.tools[0].description | length <= 4096' <<< "$reply")"

send '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"tool","arguments":{"spec":"@@ read seed.txt","key":"'"$key"'"},'"$version"'}}'
check "tools/call from a request that names its version" '["1\tseed",false,"complete"]' "$(jq -c '[.result.content[0].text, .result.isError, .result.resultType]' <<< "$reply")"

send '{"jsonrpc":"2.0","id":4,"method":"tools/list","params":{"_meta":{"io.modelcontextprotocol/protocolVersion":"1900-01-01"}}}'
check "a version it does not speak" '[4,-32022,["2026-07-28"],"1900-01-01"]' "$(jq -c '[.id, .error.code, .error.data.supported, .error.data.requested]' <<< "$reply")"

send '{"jsonrpc":"2.0","id":5,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{},"clientInfo":{"name":"tests","version":"1"}}}'
check "initialize keeps a version it speaks" '["2025-06-18",{},"txt"]' "$(jq -c '[.result.protocolVersion, .result.capabilities.tools, .result.serverInfo.name]' <<< "$reply")"
check "initialize sends instructions" "true" "$(jq -r '.result.instructions | startswith("txt reads")' <<< "$reply")"

send '{"jsonrpc":"2.0","id":6,"method":"initialize","params":{"protocolVersion":"1900-01-01","capabilities":{},"clientInfo":{"name":"tests","version":"1"}}}'
check "initialize offers its newest handshake version for one it does not speak" "2025-11-25" "$(jq -r '.result.protocolVersion' <<< "$reply")"

printf '%s\n' '{"jsonrpc":"2.0","method":"notifications/initialized"}' >&3
send '{"jsonrpc":"2.0","id":"after","method":"ping"}'
check "a notification gets no reply" '{"id":"after","jsonrpc":"2.0","result":{}}' "$reply"

send '{"jsonrpc":"2.0","id":7,"method":"tools/list"}'
check "tools/list after a handshake" '["tool",null]' "$(jq -c '[.result.tools[0].name, .result.resultType]' <<< "$reply")"

send 'not json'
check "a line that is not JSON" '[null,-32700]' "$(jq -c '[.id, .error.code]' <<< "$reply")"

send '{"jsonrpc":"2.0","id":8,"method":"resources/list"}'
check "a method it lacks" '[8,-32601]' "$(jq -c '[.id, .error.code]' <<< "$reply")"

send '{"jsonrpc":"2.0","id":9,"method":"tools/call","params":{"name":"other","arguments":{}}}'
check "a tool it lacks" '[9,-32602]' "$(jq -c '[.id, .error.code]' <<< "$reply")"

exec 3>&-
wait "$server"
check "the server exits once its input closes" 0 $?

rm -rf "$work" "$pipes"
echo "$failures failed"
[ "$failures" -eq 0 ]
