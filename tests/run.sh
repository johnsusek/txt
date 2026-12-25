#!/bin/bash
# Starts one txt server, sends it specs over small fixtures and compares the files and replies it leaves.
set -u
tool="${TXT:-$(cd "$(dirname "$0")/.." && pwd)/build/txt}"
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

# Runs a spec, its blocks the arguments after the key or else standard input as one block, under a key or with an empty one, and prints what the tool said.
# Fails if the tool marked its result as an error.
as() {
  local key="$1"
  shift
  [ $# -gt 0 ] || set -- "$(cat)"
  send "$(jq -cn --arg key "$key" '{jsonrpc: "2.0", id: 1, method: "tools/call", params: {name: "tool", arguments: ({spec: $ARGS.positional} + if $key == "" then {} else {key: $key} end)}}' --args "$@")"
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
  if [ "$2" == "$3" ]; then
    echo "ok   $1"
    return
  fi

  echo "FAIL $1"
  diff <(echo "$2") <(echo "$3") | head -20
  failures=$((failures + 1))
}

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 4-5 var x ... var y
  var x = 0.0
  var y = 0.0
  var z = 0.0
EOF
)
check "range: report" "$(printf '%s\n' 'sample.swift: +1 from 6' $'2\t' $'3\tstruct Point {' $'4\t  var x = 0.0' $'5\t  var y = 0.0' $'6\t  var z = 0.0' $'7\t}' $'8\t')" "$report"
check "range: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 0.0' '  var y = 0.0' '  var z = 0.0' '}' '' 'func main() {' '  print(Point())' '}')" "$(cat sample.swift)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 1 import
import AppKit
@@ 6+ }

extension Point {}
@@ 9 print
EOF
)
check "batch: report" "$(printf '%s\n' 'sample.swift: +2 from 7, +1 from 10' $'1\timport AppKit' $'2\t' $'3\tstruct Point {' $'5\t  var y = 0' $'6\t}' $'7\t' $'8\textension Point {}' $'9\t' $'10\tfunc main() {' $'11\t}')" "$report"
check "batch: file" "$(printf '%s\n' 'import AppKit' '' 'struct Point {' '  var x = 0' '  var y = 0' '}' '' 'extension Point {}' '' 'func main() {' '}')" "$(cat sample.swift)"

fixture sample.swift
fixture untouched.swift
report=$(run <<'EOF'
@@ sample.swift 5 var x
  var x = 1
EOF
)
check "stale guard: status" 1 $?
check "stale guard: message" 'sample.swift:5 expected "var x", found "var y = 0"; line 4 starts with it' "$report"
check "stale guard: file untouched" "$(cat untouched.swift)" "$(cat sample.swift)"

check "stale guard that no line near has: message" 'sample.swift:4 expected "nope", found "var x = 0"' "$(run $'@@ sample.swift 4 nope\nx')"
check "stale blank guard: message" 'sample.swift:4 expected a blank line, found "var x = 0"' "$(run $'@@ sample.swift 3-4 struct ...\nx')"
check "stale guard on an insertion: message" 'sample.swift:5 expected "var x", found "var y = 0"; line 4 starts with it' "$(run $'@@ sample.swift 5+ var x\n  var z = 0')"

seq 501 > far.txt
echo target >> far.txt
check "stale guard 500 lines from the line that has it" 'far.txt:2 expected "target", found "2"; line 502 starts with it' "$(run '@@ far.txt 2 target')"

fixture one.swift
run > /dev/null <<'EOF'
@@ one.swift 1 import
import AppKit
@@ sample.swift 1 nope
x
EOF
check "two files, one stale: status" 1 $?
check "two files, one stale: first file untouched" "$(cat untouched.swift)" "$(cat one.swift)"

report=$(run <<'EOF'
@@ sample.swift 3-6 struct ... }
struct Point {}
@@ 4 var x
  var x = 1
EOF
)
check "overlap: status" 1 $?
check "overlap: message" "$(printf '%s\n' 'sample.swift: 4 overlaps 3-6' "$(held 1 2)")" "$report"

run > /dev/null <<'EOF'
@@ sample.swift 2
// note
@@ 6-7 } ...
}
EOF
check "blank line guards" "$(printf '%s\n' 'import Foundation' '// note' 'struct Point {' '  var x = 0' '  var y = 0' '}' 'func main() {' '  print(Point())' '}')" "$(cat sample.swift)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 0+
// header
@@ 10+ }
// end
EOF
)
check "top and bottom: report" "$(printf '%s\n' 'sample.swift: +1 from 1' $'1\t// header' $'2\timport Foundation' $'3\t' $'10\t  print(Point())' $'11\t}' $'12\t// end')" "$report"
check "top and bottom: file" "$(printf '%s\n' '// header' "$(cat untouched.swift)" '// end')" "$(cat sample.swift)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 4-5 var x ... var y
  var both = 0
@@ 5+ var y
  var z = 0
  var w = 0
@@ 9 print
@@ 9+ print
  run()
EOF
)
check "edits that end at one line: report" "$(printf '%s\n' 'sample.swift: +1 from 6' $'2\t' $'3\tstruct Point {' $'4\t  var both = 0' $'5\t  var z = 0' $'6\t  var w = 0' $'7\t}' $'8\t' $'9\tfunc main() {' $'10\t  run()' $'11\t}')" "$report"
check "edits that end at one line: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var both = 0' '  var z = 0' '  var w = 0' '}' '' 'func main() {' '  run()' '}')" "$(cat sample.swift)"

printf 'a\r\nb\r\nc' > crlf.txt
run '@@ read crlf.txt' > /dev/null
run > /dev/null <<'EOF'
@@ crlf.txt 2 b
B
EOF
check "CRLF and no final newline kept" "610d0a420d0a63" "$(xxd -p crlf.txt)"

printf 'a\r\nb\nc\n' > mixed.txt
run '@@ read mixed.txt' > /dev/null
run > /dev/null <<'EOF'
@@ mixed.txt 3 c
C
EOF
check "mixed line endings kept on untouched lines" "610d0a620a430a" "$(xxd -p mixed.txt)"

printf 'a\r\nb\r' > bare.txt
run > /dev/null <<'EOF'
@@ bare.txt *~
a
A
EOF
check "CR at the end of a file with no final newline kept" "410d0a620d" "$(xxd -p bare.txt)"

fixture sample.swift
run > /dev/null <<'EOF'
@@ sample.swift 2
\@@ -1,2 +1,2 @@
EOF
check "escaped @@ line" "@@ -1,2 +1,2 @@" "$(sed -n 2p sample.swift)"

fixture sample.swift
run > /dev/null <<'EOF'
@@ sample.swift 2
\\@@ kept
EOF
check "escaped \\@@ line" '\@@ kept' "$(sed -n 2p sample.swift)"

report=$(run $'@@ find sample.swift\n@@')
check "unescaped @@ text: status" 1 $?
check "unescaped @@ text: message" 'block 1 line 2: a header needs a space after its @@, and a text line that starts with @@ is written \@@' "$report"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 4-5 var x
  var x = 1
EOF
)
check "range without end guard: status" 1 $?
check "range without end guard: message" "block 1 line 1: 4-5 takes its guards as FIRST ... LAST, with the three dots between them, or takes none" "$report"

report=$(run <<'EOF'
@@ sample.swift 40 x
y
EOF
)
check "past the end: status" 1 $?
check "past the end: message" "sample.swift: 40 is past the last line, 10" "$report"
refusal='block 1 line 1: no line range, and a text line that starts with @@ is written \@@'
check "line 0 is no line" "$(printf '%s\n' "$refusal" "$refusal" "$refusal")" "$(run $'@@ sample.swift 0\nx'; run $'@@ sample.swift 0~\na\nb'; run $'@@ sample.swift 0-2\nx')"
check "failed calls left the file alone" "$(cat untouched.swift)" "$(cat sample.swift)"

report=$(run <<'EOF'
@@ sample.swift 4~
x = 0
x = 10
@@ 9~
Point()
EOF
)
check "substitute: says only ok" "ok" "$report"
check "substitute: lines" "$(printf '%s\n' '  var x = 10' '  print()')" "$(sed -n '4p;9p' sample.swift)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 5~
x = 0
x = 1
EOF
)
check "stale substitute: status" 1 $?
check "stale substitute: message" 'sample.swift:5 lacks "x = 0", found "var y = 0"; line 4 has it' "$report"
check "stale substitute that no line near has: message" 'sample.swift:5 lacks "nope", found "var y = 0"' "$(run $'@@ sample.swift 5~\nnope\nx')"

report=$(run <<'EOF'
@@ sample.swift 9~
in
on
EOF
)
check "ambiguous substitute: status" 1 $?
check "ambiguous substitute: message" 'sample.swift:9 has "in" 2 times' "$report"

report=$(run <<'EOF'
@@ sample.swift 4~ var x
x = 0
x = 1
EOF
)
check "substitute with a guard: status" 1 $?
check "substitute with a guard: message" "block 1 line 1: 4~ takes no guard" "$report"

report=$(run <<'EOF'
@@ sample.swift 4~
EOF
)
check "substitute without text: status" 1 $?
check "substitute without text: message" "sample.swift: 4~ takes the old text on one line and the new text on the next" "$report"
report=$(run $'@@ sample.swift 4~\nx = 0\nx = 1\nx = 2')
check "substitute with three lines: message" "sample.swift: 4~ takes the old text on one line and the new text on the next" "$report"
report=$(run $'@@ sample.swift 4~\n\nx = 1')
check "substitute without old text: message" "sample.swift: 4~ takes the old text on one line and the new text on the next" "$report"
check "failed substitutes left the file alone" "$(cat untouched.swift)" "$(cat sample.swift)"

report=$(run '@@ read sample.swift 3-4 9')
check "print: numbered lines, then the count" "$(printf '3\tstruct Point {\n4\t  var x = 0\n9\t  print(Point())\n10 lines')" "$report"

report=$(run '@@ read sample.swift 9-')
check "print: open range" "$(printf '9\t  print(Point())\n10\t}')" "$report"

report=$(run '@@ read sample.swift 11-')
check "print: open range past the end" "sample.swift: 11 is past the last line, 10" "$report"
check "print: a final line break" "$(printf '1\timport Foundation\n10 lines')" "$(run $'@@ read sample.swift 1\n')"
check "print: line 0 is no line" "sample.swift 0-2: cannot read" "$(run '@@ read sample.swift 0-2')"
check "print: a range too long for a number" "$(printf '%s\n' 'sample.swift 123456789012345678901234-: cannot read' 'sample.swift 1-123456789012345678901234: cannot read')" "$(run '@@ read sample.swift 123456789012345678901234-'; run '@@ read sample.swift 1-123456789012345678901234')"

fixture range.swift
run $'@@ range.swift 4-4 var x\n  var x = 1' > /dev/null
check "a range of one line" "  var x = 1" "$(sed -n 4p range.swift)"

{ printf 'a\0b\n'; seq 1 2000; } > numbers.bin
check "print: a line past the first 8000 bytes of a binary file" $'2001\t2000' "$(run '@@ read numbers.bin 2001')"

printf '%s\n' 'import Foundation' '' 'struct Shape {' '  var sides = 0' '' '  func area() -> Double {' '    if sides > 2 {' '      return 1' '    } else {' '      return 0' '    }' '  }' '' '  var name: String { "shape" }' '}' '' 'func main()' '{' '  for side in 1...3 {' '    print(side)' '  }' '}' > shape.swift
report=$(as "" '@@ read shape.swift outline' | tail -n +2)
check "outline: the lines that open a block, then the count" "$(printf '3\tstruct Shape {\n6\t  func area() -> Double {\n17\tfunc main()\n22 lines')" "$report"

report=$(run '@@ read shape.swift 4-12 outline')
check "outline of a range: its own two depths" "$(printf '6\t  func area() -> Double {\n22 lines')" "$report"

report=$(run '@@ read shape.swift 30- outline')
check "outline of a range past the end" "shape.swift: 30 is past the last line, 22" "$report"

report=$(run <<'EOF'
@@ shape.swift 6
  func area() -> Int {
@@ 7
    if sides > 3 {
EOF
)
check "outline: printed lines count as read: status" 1 $?
check "outline: printed lines count as read: message" "$(printf '%s\n' 'shape.swift:7 was not read' "$(held 1 2)")" "$report"
run $'@@ shape.swift 6\n  func area() -> Int {' > /dev/null
check "outline: a printed line is edited by its number" "  func area() -> Int {" "$(sed -n 6p shape.swift)"

printf '%s\n' '# Title' '' 'Text.' '' '## Fees' '' '```' '# not a heading' '```' '' '### Late fees' '' '#hashtag' '' '## Refunds' > guide.md
report=$(run '@@ read guide.md outline')
check "outline of Markdown: headings at two levels" "$(printf '1\t# Title\n5\t## Fees\n15\t## Refunds\n15 lines')" "$report"

report=$(run '@@ read guide.md 2-14 outline')
check "outline of a Markdown range" "$(printf '5\t## Fees\n11\t### Late fees\n15 lines')" "$report"

printf '%s\n' 'alpha' 'beta' > flat.txt
report=$(run '@@ read flat.txt outline')
check "outline of a file with no blocks" "$(printf 'flat.txt: nothing to outline\n2 lines')" "$report"

seq 1 250 | sed 's/.*/key&:\n  value/' > deep.yml
report=$(run '@@ read deep.yml outline' | tail -3)
check "outline prints 200 lines at most" "$(printf '399\tkey200:\n... 50 more from line 401\n500 lines')" "$report"

printf '%s\n' 'first:' '  second' > outline
report=$(run '@@ read outline')
check "a file named outline is read whole" "$(printf '1\tfirst:\n2\t  second')" "$report"

report=$(run '@@ read outline outline')
check "a file named outline is outlined" "$(printf '1\tfirst:\n2 lines')" "$report"

printf '%s\n' 'a' 'b' 'c' 'd' > fresh.txt
report=$(run <<'EOF'
@@ fresh.txt 2-3 b ... c
x
EOF
)
check "unread range: status" 1 $?
check "unread range: message" "fresh.txt:2 was not read" "$report"

run '@@ read fresh.txt 2-3' > /dev/null
report=$(run <<'EOF'
@@ fresh.txt 1-2 a ... b
x
EOF
)
check "partly read range: message" "fresh.txt:1 was not read" "$report"
check "unread ranges left the file alone" "$(printf '%s\n' 'a' 'b' 'c' 'd')" "$(cat fresh.txt)"

printf '%s\n' 'func run() {' '  step(1)' '  step(2)' '}' > middle.txt
run '@@ read middle.txt' > /dev/null
printf '%s\n' 'func run() {' '  step(1)' '  step(3)' '}' > middle.txt
report=$(run <<'EOF'
@@ middle.txt 1-4 func run ... }
func run() {}
EOF
)
check "changed middle: status" 1 $?
check "changed middle: message" "middle.txt:3 changed since it was read" "$report"
check "changed middle: file untouched" "$(printf '%s\n' 'func run() {' '  step(1)' '  step(3)' '}')" "$(cat middle.txt)"

fixture sample.swift
run > /dev/null <<'EOF'
@@ sample.swift 3+ struct
  var w = 0
  var v = 0
EOF
report=$(run <<'EOF'
@@ sample.swift 4-7 var w ... var y
  var only = 0
@@ 10-12 func ... }
EOF
)
check "record follows an edit: status" 0 $?
check "record follows an edit: report" "$(printf '%s\n' 'sample.swift: -3 from 8' $'2\t' $'3\tstruct Point {' $'4\t  var only = 0' $'5\t}' $'6\t')" "$report"
check "record follows an edit: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var only = 0' '}' '')" "$(cat sample.swift)"

printf '%s\n' 'aXbXc' 'X' 'none' > letters.txt
report=$(run <<'EOF'
@@ letters.txt *~
X
YY
EOF
)
check "swap everywhere: report" "letters.txt: 3 swapped" "$report"
check "swap everywhere: file" "$(printf '%s\n' 'aYYbYYc' 'YY' 'none')" "$(cat letters.txt)"

report=$(run <<'EOF'
@@ letters.txt *~
X
Z
EOF
)
check "swap everywhere, no hit: status" 1 $?
check "swap everywhere, no hit: message" 'letters.txt lacks "X"' "$report"

printf '%s\n' 'aba' > touching.txt
report=$(run $'@@ touching.txt *~\nb\nB\n@@ *~\na\nA')
check "swaps everywhere that touch: report" "touching.txt: 1 swapped, 2 swapped" "$report"
check "swaps everywhere that touch: file" "ABA" "$(cat touching.txt)"

printf '%s\n' 'xabc' > clash.txt
report=$(run $'@@ clash.txt *~\na\nA\n@@ *~\nc\nC\n@@ *~\nbc\nX')
check "swaps everywhere that overlap: message" "$(printf '%s\n' 'clash.txt:1 *~ "bc" overlaps *~ "c"' "$(held 2 3)")" "$report"
check "swaps everywhere that overlap: file untouched" "xabc" "$(cat clash.txt)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 3-6 struct ... }
struct Point { var x = 0 }
@@ *~
Point
Spot
EOF
)
check "swap everywhere beside a range: report" "$(printf '%s\n' 'sample.swift: 1 swapped, -3 from 7' $'1\timport Foundation' $'2\t' $'3\tstruct Point { var x = 0 }' $'4\t' $'5\tfunc main() {')" "$report"
check "swap everywhere beside a range: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point { var x = 0 }' '' 'func main() {' '  print(Spot())' '}')" "$(cat sample.swift)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 9~
Point()
Point(x: 1)
@@ *~
Point
Spot
EOF
)
check "swap everywhere on a swapped line: status" 1 $?
check "swap everywhere on a swapped line: message" "$(printf '%s\n' 'sample.swift: *~ overlaps 9~' "$(held 1 2)")" "$report"
check "swap everywhere on a swapped line: file untouched" "$(cat untouched.swift)" "$(cat sample.swift)"

report=$(run <<'EOF'
@@ sample.swift *~/
var (\w) = 0
let $1: Int = 0
@@ 9~/
print\((.*)\)$
debugPrint($1)
EOF
)
check "regex: report" "sample.swift: 2 swapped" "$report"
check "regex: lines" "$(printf '%s\n' '  let x: Int = 0' '  let y: Int = 0' '  debugPrint(Point())')" "$(sed -n '4p;5p;9p' sample.swift)"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift *~/
[unclosed
x
EOF
)
check "bad regex: status" 1 $?
check "bad regex: message" "sample.swift: *~/ has a bad regex" "${report:0:33}"

report=$(run <<'EOF'
@@ sample.swift *~/
x*
y
EOF
)
check "empty regex: status" 1 $?
check "empty regex: message" "sample.swift: *~/ regex matches empty text" "$report"
check "empty regex before another regex" "sample.swift: 4~/ regex matches empty text" "$(run $'@@ sample.swift 4~/\nx*\ny\n@@ 9~/\nprint\nshow')"

report=$(run <<'EOF'
@@ sample.swift 9~/
\w+
name
EOF
)
check "ambiguous regex: message" 'sample.swift:9 has "\w+" 2 times' "$report"
check "failed regexes left the file alone" "$(cat untouched.swift)" "$(cat sample.swift)"

printf '%s\n' 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac' 'ab' > slow.txt
report=$(run <<'EOF'
@@ slow.txt *~/
(a|a)*b
X
EOF
)
check "regex that gives up, everywhere: status" 1 $?
check "regex that gives up, everywhere: message" "slow.txt:1 *~/ regex failed: too many steps" "$(head -1 <<< "$report")"

report=$(run <<'EOF'
@@ slow.txt 1~/
(a|a)*b
X
EOF
)
check "regex that gives up, on a line: status" 1 $?
check "regex that gives up, on a line: message" "slow.txt: 1~/ regex failed: too many steps" "$(head -1 <<< "$report")"

report=$(run <<'EOF'
@@ slow.txt *~/
((a?){100}){100}
X
EOF
)
check "regex that matches empty text through nested quantifiers" "slow.txt: *~/ regex matches empty text" "$report"
check "regexes that gave up left the file alone" "$(printf '%s\n' 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac' 'ab')" "$(cat slow.txt)"

printf '%s\n' 'abcbd' 'x = 1, y: 2' 'xa ya' 'a' > js.txt
run $'@@ js.txt *~/\nb\n[$`]' > /dev/null
check "regex: \$\` is all the line before each match" 'a[a]c[abc]d' "$(sed -n 1p js.txt)"
run $'@@ js.txt 2~/\n(?<name>\\w) = (\\d)\n$<name>:$2:$0:$00:$5' > /dev/null
check "regex: named groups, and \$0 or a group past the last kept as written" 'x:1:$0:$00:$5, y: 2' "$(sed -n 2p js.txt)"
run $'@@ js.txt 2~/\n(y): 2\n$10' > /dev/null
check "regex: \$10 with one group is \$1 then 0" 'x:1:$0:$00:$5, y0' "$(sed -n 2p js.txt)"
run $'@@ js.txt 3~/\n(?<=y)a\nB' > /dev/null
check "regex: lookbehind" 'xa yB' "$(sed -n 3p js.txt)"
run $'@@ js.txt 3~/\n(?i:XA)\nC' > /dev/null
check "regex: a flag on a group" 'C yB' "$(sed -n 3p js.txt)"
run $'@@ js.txt 4~/\n(x)?a\\1\nD' > /dev/null
check "regex: a reference to a group that took no part matches empty" 'D' "$(sed -n 4p js.txt)"
printf 'b ax\n' > branches.txt
run $'@@ branches.txt *~/\n(?<n>a)x|(?<n>b)\n[$<n>]' > /dev/null
check "regex: a name two branches share stands for the group that took part" '[b] [a]' "$(cat branches.txt)"
printf 'a\n' > edge.txt
check "regex: an empty match right after a match at the end of a line" 'edge.txt:1 regex matches empty text' "$(run $'@@ edge.txt *~/\na|\\b\nX' | head -1)"
check "regex: a literal ] is refused with the u flag's way to write it" 'block 1 line 1: find has a bad regex: syntax error; with the u flag a literal {, } or ] is written \{, \} or \]' "$(run $'@@ find/ edge.txt\na]')"
check "regex: an octal escape is refused with the way to write a code" 'block 1 line 1: find has a bad regex: back reference out of range in regular expression; a character by its code is written \x61' "$(run $'@@ find/ edge.txt\n\\141')"
check "regex: a flag for the whole regex is refused with the way to put it on a group" "block 1 line 1: find has a bad regex: expecting ':'; a flag goes on a group, as (?i:abc)" "$(run $'@@ find/ edge.txt\n(?i)a')"
check "regex: a flag for the whole regex beside a ] gets only the group hint" "block 1 line 1: find has a bad regex: expecting ':'; a flag goes on a group, as (?i:abc)" "$(run $'@@ find/ edge.txt\n(?i)items[0]')"
check "regex: a literal { after text is refused with the u flag's way to write it" "block 1 line 1: find has a bad regex: invalid repetition count; with the u flag a literal {, } or ] is written \{, \} or \]" "$(run $'@@ find/ edge.txt\nif (x) {')"
check "regex: a repeated quantifier gets no u flag hint" "block 1 line 1: find has a bad regex: nothing to repeat" "$(run $'@@ find/ edge.txt\na++')"
check "regex: nothing to repeat beside a ] gets no u flag hint" "block 1 line 1: find has a bad regex: nothing to repeat" "$(run $'@@ find/ edge.txt\n*]')"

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

report=$(run <<'EOF'
@@ real.swift 2
// one
@@ link.swift 3 struct
// two
EOF
)
check "one file under two names: status" 1 $?
check "one file under two names: message" "$(printf '%s\n' 'link.swift names the same file as real.swift' "$(held 1 2)")" "$report"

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
check "one file under two hard links: still one file" "2" "$(links real.swift)"

run '@@ read hard.swift 1' > /dev/null
run > /dev/null <<'EOF'
@@ hard.swift 1 import
import SwiftUI
EOF
check "edit under one hard link: the other name shows it" "import SwiftUI" "$(head -1 real.swift)"
check "edit under one hard link: still one file" "2" "$(links real.swift)"
check "edit under one hard link: no temporary files left" "" "$(ls | grep '\.txt-')"

printf '%s\n' 'one' 'two' 'three' > shared.txt
first=$(as "" '@@ read shared.txt')
mine=$(echo "$first" | head -1)
mine=${mine#key }
check "read without a key: lines follow the key" "$(printf '1\tone\n2\ttwo\n3\tthree')" "$(echo "$first" | tail -n +2)"
other=$(as "" '@@ read shared.txt' | head -1)
other=${other#key }
check "read without a key: each gets its own" "2" "$(printf '%s\n' "$mine" "$other" | sort -u | grep -c '^[a-z][a-z0-9][a-z0-9][a-z0-9]$')"
check "read under a key: no key line" "$(printf '2\ttwo\n3 lines')" "$(as "$mine" '@@ read shared.txt 2')"

as "$other" > /dev/null <<'EOF'
@@ shared.txt 2 two
TWO
EOF
report=$(as "$mine" <<'EOF'
@@ shared.txt 2 TWO
mine
EOF
)
check "another key's edit does not vouch: status" 1 $?
check "another key's edit does not vouch: message" "shared.txt:2 changed since it was read" "$report"
check "another key's edit does not vouch: file" "$(printf '%s\n' 'one' 'TWO' 'three')" "$(cat shared.txt)"

printf '%s\n' '{' 'x' '}' 'y' '}' > braces.txt
as "$mine" '@@ read braces.txt' > /dev/null
as "$other" > /dev/null <<'EOF'
@@ braces.txt 1+ {
n1
n2
EOF
report=$(as "$mine" <<'EOF'
@@ braces.txt 5 }
} // end
EOF
)
check "lines another key moved: status" 1 $?
check "lines another key moved: message" "braces.txt:5 has to be read again: line 2 changed since it was read" "$report"

as "$mine" '@@ read braces.txt 5' > /dev/null
as "$mine" > /dev/null <<'EOF'
@@ braces.txt 5 }
} // end
EOF
check "lines another key moved: pass once read again" "} // end" "$(sed -n 5p braces.txt)"

report=$(as "" <<'EOF'
@@ braces.txt 1 {
open
EOF
)
check "range edit without a key: status" 1 $?
check "range edit without a key: message" "braces.txt: 1 needs your key, which a read or find prints" "$report"

as "" > /dev/null <<'EOF'
@@ braces.txt 4~
x
z
EOF
check "swap without a key" "z" "$(sed -n 4p braces.txt)"

report=$(as "$mine" <<'EOF'
@@ braces.txt 5 }
}
EOF
)
check "edit without the key leaves its holder to read again" "braces.txt:5 has to be read again: line 4 changed since it was read" "$report"

report=$(as zzzz '@@ read braces.txt')
check "unknown key: status" 1 $?
check "unknown key: message" "unknown key zzzz: a read or find without a key prints a new one" "$report"

mkdir -p tree/src/deep tree/.hidden
printf '%s\n' 'let a = old(1)' 'let b = keep(2)' 'let c = old(3)' > tree/src/one.swift
printf '%s\n' 'old() here' > tree/src/deep/two.swift
printf '%s\n' 'old() hidden' > tree/.hidden/three.swift
printf '%s\n' 'old() text' > tree/src/notes.md

report=$(run $'@@ find tree\nold(')
check "find in a folder: hidden folders skipped" "$(printf '%s\n' '== tree/src/deep/two.swift' '1	old() here' '== tree/src/notes.md' '1	old() text' '== tree/src/one.swift' '1	let a = old(1)' '3	let c = old(3)')" "$report"

report=$(run $'@@ find tree/src/*.swift\nold(')
check "find with a glob: * stays in its folder" "$(printf '%s\n' '== tree/src/one.swift' '1	let a = old(1)' '3	let c = old(3)')" "$report"

report=$(run $'@@ find tree/**/*.{swift,md}\nold()')
check "find with ** and braces" "$(printf '%s\n' '== tree/src/deep/two.swift' '1	old() here' '== tree/src/notes.md' '1	old() text')" "$report"

report=$(run $'@@ find/ tree/src/one.swift\nold\\(\\d\\)')
check "find with a regex" "$(printf '%s\n' '== tree/src/one.swift' '1	let a = old(1)' '3	let c = old(3)')" "$report"

printf '%s\n' 'date 2025-12-22' 'xxxxxxxxxx' 'a]c' > counted.txt

report=$(run $'@@ find/ counted.txt\n\\d{4}-\\d{2}')
check "find with a regex: the numbers in {n} are not looked for" "$(printf '%s\n' '== counted.txt' '1	date 2025-12-22')" "$report"

report=$(run $'@@ find/ counted.txt\nx{10}')
check "find with a regex: a counted character" "$(printf '%s\n' '== counted.txt' '2	xxxxxxxxxx')" "$report"

report=$(run $'@@ find/ counted.txt\n\\x64ate')
check "find with a regex: a hex escape" "$(printf '%s\n' '== counted.txt' '1	date 2025-12-22')" "$report"

report=$(run $'@@ find/ counted.txt\n[x\\]y]c')
check "find with a regex: an escaped ] in a set" "$(printf '%s\n' '== counted.txt' '3	a]c')" "$report"

report=$(run $'@@ find tree\nnowhere')
check "find with no match" 'no line holds "nowhere"' "$report"

report=$(run $'@@ find tree/{src,deep\nold')
check "find with a brace left open: status" 1 $?
check "find with a brace left open: message" "tree/{src,deep: bad pattern" "$report"

mkdir -p 'two words'
printf '%s\n' 'old() spaced' 'kept' > 'two words/a file.swift'
report=$(run $'@@ find two words\nold(')
check "find in a folder with a space in its name" "$(printf '%s\n' '== two words/a file.swift' '1	old() spaced')" "$report"

report=$(run '@@ read two words/a file.swift 2')
check "read of a path with spaces, and a range" "2	kept" "$report"

report=$(run '@@ read two words/a file.swift 1 2-')
check "read of a path with spaces, and two ranges" "$(printf '%s\n' '1	old() spaced' '2	kept')" "$report"

run > /dev/null <<'EOF'
@@ two words/a file.swift 2 kept
held
EOF
check "edit of a path with spaces" "held" "$(tail -1 'two words/a file.swift')"

mkdir -p 'routes/[id]'
printf '%s\n' 'old() route' > 'routes/[id]/page.swift'
report=$(run $'@@ find routes/[id]\nold(')
check "find in a folder whose name reads as a pattern" "$(printf '%s\n' '== routes/[id]/page.swift' '1	old() route')" "$report"

report=$(run $'@@ find tree/[z-a]*\nold')
check "find with a set that runs backwards: status" 1 $?
check "find with a set that runs backwards: message" "tree/[z-a]*: bad pattern" "$report"

# A listing of a glob, as names only.
listed() {
  run "@@ find $1" | sed -n 's/^== \(.*\) (.*/\1/p'
}

mkdir -p globs/g globs/src
for name in ']x' 'ax' 'bx' 'a}' '{b}' a b c é ab; do printf 'x\n' > "globs/$name.txt"; done
for name in a bc bd be; do printf 'x\n' > "globs/g/$name"; done
printf 'x\n' > globs/src/a.rs
check "glob: a ] first in a set is one of its members" 'globs/]x.txt' "$(listed 'globs/[]]x.txt')"
check "glob: a ] first in a negated set is one of its members" "$(printf '%s\n' globs/ax.txt globs/bx.txt)" "$(listed 'globs/[!]]x.txt')"
check "glob: a range from a ] first in a set" "$(printf '%s\n' 'globs/]x.txt' globs/ax.txt)" "$(listed 'globs/[]-a]x.txt')"
check "glob: braces inside braces" "$(printf '%s\n' globs/a.txt globs/b.txt globs/c.txt)" "$(listed 'globs/{a,{b,c}}.txt')"
check "glob: braces inside a choice" "$(printf '%s\n' globs/g/a globs/g/bc globs/g/bd)" "$(listed 'globs/g/{a,b{c,d}}')"
check "glob: a negated set takes no /" 'globs/**/src[!x]a.rs matches no file' "$(run '@@ find globs/**/src[!x]a.rs')"
check "glob: two slashes in a row are one" 'globs/src/a.rs' "$(listed 'globs/src//*.rs')"
check "glob: ? takes one character of two bytes" "$(printf '%s\n' globs/a.txt globs/b.txt globs/c.txt globs/é.txt)" "$(listed 'globs/?.txt')"
check "glob: a set holds a character of two bytes" 'globs/é.txt' "$(listed 'globs/[é].txt')"

# Four stars tried every way over a name of 200 characters take about 15 seconds.
mkdir -p stars
printf 'x\n' > "stars/$(printf 'a%.0s' {1..200})"
SECONDS=0
check "glob: many stars over a long name" 'stars/*a*a*a*a*q matches no file' "$(run '@@ find stars/*a*a*a*a*q')"
check "glob: many stars over a long name take no time" 1 $((SECONDS < 5))
check "glob: many stars over a long name that fits" "stars/$(printf 'a%.0s' {1..200})" "$(listed 'stars/*a*a*a*a*a*a*a*a*')"

report=$(run $'@@ find nothing/*.swift\nold')
check "find in a place with no files: status" 1 $?
check "find in a place with no files: message" "nothing/*.swift matches no file" "$report"

run > /dev/null <<'EOF'
@@ find tree/src/one.swift
old(
@@ % :~
old(
new(
EOF
check "% :~ swaps on found lines" "$(printf '%s\n' 'let a = new(1)' 'let b = keep(2)' 'let c = new(3)')" "$(cat tree/src/one.swift)"

run > /dev/null <<'EOF'
@@ find tree/src
new(
@@ % *~
let
var
EOF
check "% *~ swaps in found files" "$(printf '%s\n' 'var a = new(1)' 'var b = keep(2)' 'var c = new(3)')" "$(cat tree/src/one.swift)"

report=$(run <<'EOF'
@@ find tree/src
absent
@@ % *~
a
b
EOF
)
check "% after an empty find: status" 1 $?
check "% after an empty find: message" "$(printf '%s\n' 'no line holds "absent"' '%: the find before it matched nothing')" "$report"

report=$(run <<'EOF'
@@ % *~
a
b
EOF
)
check "% after an empty find in an earlier call: message" "$(printf '%s\n' '% is find "absent" in tree/src: 0 lines in 0 files' '%: the find before it matched nothing')" "$report"

printf '%s\n' 'alpha' 'beta' 'gamma' > found.txt
run $'@@ find found.txt\nbeta' > /dev/null
run > /dev/null <<'EOF'
@@ found.txt 2 beta
BETA
EOF
check "found lines count as read" "$(printf '%s\n' 'alpha' 'BETA' 'gamma')" "$(cat found.txt)"

printf 'short\n%0400d\n' 0 > wide.txt
report=$(run $'@@ find wide.txt\n0')
check "find cuts a wide line" "$(printf '%s\n' '== wide.txt' "2	$(printf '%0300d' 0)...")" "$report"
report=$(run <<'EOF'
@@ wide.txt 2 0
x
EOF
)
check "a cut line does not count as read" "wide.txt:2 was not read" "$report"

seq 1 250 | sed 's/^/hit /' > many.txt
report=$(run $'@@ find many.txt\nhit' | tail -1)
check "find prints 200 lines at most" "... 50 more lines in 1 file" "$report"

report=$(run $'@@ read found.txt 1\n@@ read wide.txt 1')
check "two reads are headed by their paths" "$(printf '%s\n' '== found.txt' '1	alpha' '3 lines' '== wide.txt' '1	short' '2 lines')" "$report"

report=$(run <<'EOF'
@@ read found.txt 9
@@ found.txt 1 alpha
x
EOF
)
check "a failed read stops the edits: status" 1 $?
check "a failed read stops the edits: message" "$(printf '%s\n' 'found.txt: 9 is past the last line, 3' 'nothing edited, since a read or find failed')" "$report"
check "a failed read stops the edits: file" "alpha" "$(head -1 found.txt)"

report=$(run <<'EOF'
@@ read found.txt
@@ found.txt 1 alpha
first
EOF
)
check "a read and an edit in one call: prints the read" "$(printf '%s\n' '1	alpha' '2	BETA' '3	gamma' 'found.txt:' '1	first' '2	BETA' '3	gamma')" "$report"
check "a read and an edit in one call: edits" "first" "$(head -1 found.txt)"

run > /dev/null <<'EOF'
@@ write made/new.txt
one
\@@ two
EOF
check "write makes a file and its folders" "$(printf '%s\n' 'one' '@@ two')" "$(cat made/new.txt)"

run > /dev/null <<'EOF'
@@ made/new.txt 1 one
uno
EOF
check "written lines count as read" "uno" "$(head -1 made/new.txt)"

mkdir actual
ln -s actual alias
run > /dev/null <<'EOF'
@@ write alias/new.txt
one
EOF
run > /dev/null <<'EOF'
@@ alias/new.txt 1 one
uno
EOF
check "lines written through a linked folder count as read" "uno" "$(cat actual/new.txt)"

report=$(run <<'EOF'
@@ write nest
one
@@ write nest/inner.txt
two
EOF
)
check "a file written as the folder of another: message" "$(printf '%s\n' 'nest is also the folder of nest/inner.txt' "$(held 1 2)")" "$report"
check "a file written as the folder of another: nothing made" "" "$(ls -d nest 2>/dev/null)"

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

printf '%s\n' 'a' 'b' > unread.txt
report=$(run <<'EOF'
@@ write unread.txt
c
EOF
)
check "write over an unread file: status" 1 $?
check "write over an unread file: message" "unread.txt: read all of it in an earlier call before writing over it" "$report"

printf '%s\n' 'a' 'b' > same.txt
report=$(run <<'EOF'
@@ read same.txt
@@ write same.txt
c
EOF
)
check "a read and a write of one file in one call: status" 1 $?
check "a read and a write of one file in one call: message" "$(printf '%s\n' '1	a' '2	b' 'same.txt: read all of it in an earlier call before writing over it')" "$report"
check "a read and a write of one file in one call: file" "a" "$(head -1 same.txt)"

report=$(as "" <<'EOF'
@@ write unread.txt
c
EOF
)
check "write over a file without a key: message" "unread.txt: writing over a file needs your key, which a read or find prints" "$report"

run '@@ read unread.txt' > /dev/null
run > /dev/null <<'EOF'
@@ write unread.txt
c
EOF
check "write over a read file" "c" "$(cat unread.txt)"

report=$(run <<'EOF'
@@ write unread.txt
d
@@ unread.txt 1 c
e
EOF
)
check "write and edit one file: message" "unread.txt is both written and edited" "$report"

report=$(run <<'EOF'
@@ read unread.txt
stray
EOF
)
check "text after a read: message" "block 1 line 1: text after a header that takes none" "$report"
check "read with its file on the next line" "block 1 line 1: read needs a file" "$(run $'@@ read\nunread.txt')"
check "an empty block" "block 1 line 1: a block starts with an @@ header" "$(run '')"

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

printf 'caf\xe9\nplain\n' > latin.txt
report=$(run '@@ read latin.txt')
check "bytes that are not UTF-8: shown as the replacement character" "$(printf '1\tcaf\xef\xbf\xbd\n2\tplain')" "$report"
run > /dev/null <<'EOF'
@@ latin.txt 2 plain
PLAIN
EOF
check "bytes that are not UTF-8: kept on a line no edit touches" "636166e90a504c41494e0a" "$(xxd -p latin.txt)"

send '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tool","arguments":{"spec":["@@ write escapes.txt\n\ud83d\ude00\t\"\\ \u00e9"]}}}'
check "JSON escapes in a spec reach the file as their characters" "$(printf '\xf0\x9f\x98\x80\t"\\ \xc3\xa9')" "$(cat escapes.txt)"

spec_refused='["spec has to be a list of strings, and key a string if there is one",true]'
send '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tool","arguments":{"spec":"@@ read seed.txt"}}}'
check "a spec that is no list" "$spec_refused" "$(jq -c '[.result.content[0].text, .result.isError]' <<< "$reply")"
send '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tool","arguments":{"spec":["@@ read seed.txt",1]}}}'
check "a block that is no string" "$spec_refused" "$(jq -c '[.result.content[0].text, .result.isError]' <<< "$reply")"
send '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"tool","arguments":{"spec":[]}}}'
check "a spec with no blocks" "nothing to do" "$(jq -r '.result.content[0].text' <<< "$reply")"

fixture blocks.swift
run $'@@ blocks.swift swap\n  var x = 0\n@@ with\n  var x = 1' $'@@ swap\n  print(Point())\n@@ with\n  print(Point(), 2)' $'@@ blocks.swift $+\n// end' > /dev/null
check "blocks: a swap, a swap with no path and an append" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 1' '  var y = 0' '}' '' 'func main() {' '  print(Point(), 2)' '}' '// end')" "$(cat blocks.swift)"

fixture blocks.swift
run $'@@ blocks.swift swap\n  var y = 0\n' $'@@ blocks.swift $+\n// end' > /dev/null
check "blocks: a line break ending a swap's block is taken as a spec's last one" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 0' '}' '' 'func main() {' '  print(Point())' '}' '// end')" "$(cat blocks.swift)"

run $'@@ write first.txt\none\n' $'@@ write second.txt\ntwo' > /dev/null
check "blocks: a write drops its block's final line break" "one|two" "$(cat first.txt)|$(cat second.txt)"

check "blocks: text opening a block" "block 2 line 1: a block starts with an @@ header" "$(run '@@ read blocks.swift' 'stray')"
check "blocks: with in a block of its own" "block 2 line 1: with goes in the block of its swap, after the lines to find" "$(run $'@@ blocks.swift swap\n  var x = 0' $'@@ with\n  var x = 2')"
check "blocks: an error names its block and its line there" 'block 2 line 3: no line range, and a text line that starts with @@ is written \@@' "$(run '@@ read blocks.swift' $'@@ blocks.swift swap\nb\n@@ foo')"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift 4-5
  var x = 1
@@ 8+
  let point = Point()
EOF
)
check "edits without guards: report" "$(printf '%s\n' 'sample.swift: -1 from 6, 0 from 9' $'2\t' $'3\tstruct Point {' $'4\t  var x = 1' $'5\t}' $'6\t' $'7\tfunc main() {' $'8\t  let point = Point()' $'9\t  print(Point())' $'10\t}')" "$report"
check "edits without guards: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 1' '}' '' 'func main() {' '  let point = Point()' '  print(Point())' '}')" "$(cat sample.swift)"

printf '%s\n' 'a' 'b' 'c' 'd' > loose.txt
report=$(run $'@@ loose.txt 2-3\nx')
check "range without guards, unread: status" 1 $?
check "range without guards, unread: message" "loose.txt:2 was not read" "$report"

report=$(run $'@@ loose.txt 2+\nx')
check "insertion without a guard, unread: message" "loose.txt:2 was not read" "$report"

report=$(run $'@@ loose.txt 1 nope\nx\n@@ 3\ny')
check "a stale guard and an unread line in one call: message" "$(printf '%s\n' 'loose.txt:1 expected "nope", found "a"' 'loose.txt:3 was not read')" "$report"

report=$(as "" $'@@ loose.txt 2+\nx')
check "insertion without a guard or a key: message" "loose.txt: 2+ needs your key, which a read or find prints" "$report"

run $'@@ loose.txt 2+ b\nx' > /dev/null
check "insertion with a guard, unread" "$(printf '%s\n' 'a' 'b' 'x' 'c' 'd')" "$(cat loose.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' 'six' > around.txt
report=$(run $'@@ find around.txt +1\nthree')
check "find with lines around a match" "$(printf '%s\n' '== around.txt' '2	two' '3	three' '4	four')" "$report"

report=$(run $'@@ around.txt 2-4\nmiddle')
check "lines around a match count as read: report" "$(printf '%s\n' 'around.txt: -2 from 5' $'1\tone' $'2\tmiddle' $'3\tfive' $'4\tsix')" "$report"
check "lines around a match count as read: file" "$(printf '%s\n' 'one' 'middle' 'five' 'six')" "$(cat around.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' 'six' > around.txt
report=$(run $'@@ find around.txt +1\no')
check "matches close together print each line once" "$(printf '%s\n' '== around.txt' '1	one' '2	two' '3	three' '4	four' '5	five')" "$report"

fixture sample.swift
report=$(run <<'EOF'
@@ sample.swift swap
  var x = 0
  var y = 0
@@ with
  var x = 0.0
  var y = 0.0
  var z = 0.0
EOF
)
check "swap of lines: report" "$(printf '%s\n' 'sample.swift: +1 from 6' $'2\t' $'3\tstruct Point {' $'4\t  var x = 0.0' $'5\t  var y = 0.0' $'6\t  var z = 0.0' $'7\t}' $'8\t')" "$report"
check "swap of lines: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 0.0' '  var y = 0.0' '  var z = 0.0' '}' '' 'func main() {' '  print(Point())' '}')" "$(cat sample.swift)"

fixture sample.swift
run $'@@ sample.swift swap\n  var y = 0' > /dev/null
check "swap of lines with nothing to put in: file" "$(printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 0' '}' '' 'func main() {' '  print(Point())' '}')" "$(cat sample.swift)"

printf '%s\n' 'a' 'b' 'c' > never.txt
report=$(run $'@@ never.txt swap\nb\n@@ with\nB')
check "swap of lines in a file never read: report" "$(printf '%s\n' 'never.txt:' $'1\ta' $'2\tB' $'3\tc')" "$report"
check "swap of lines in a file never read: file" "$(printf '%s\n' 'a' 'B' 'c')" "$(cat never.txt)"

fixture sample.swift
report=$(run $'@@ sample.swift swap\n  var x = 0\n  var q = 0\n@@ with\nnone')
check "swap of lines that part ways: status" 1 $?
check "swap of lines that part ways: message" 'sample.swift: swap matches 1 of its 2 lines from line 4, then line 5 is "var y = 0" where it has "var q = 0"' "$report"
check "swap of lines that part ways at the last line: message" 'sample.swift: swap matches 1 of its 2 lines from line 9, then line 10 is "}" where it has "end"' "$(run $'@@ sample.swift swap\n  print(Point())\nend\n@@ with\nX')"

printf '%s\n' a b x a b y > ties.txt
check "swap of lines that part ways in two places names the first" 'ties.txt: swap matches 2 of its 3 lines from line 1, then line 3 is "x" where it has "c"' "$(run $'@@ ties.txt swap\na\nb\nc\n@@ with\nX')"

report=$(run $'@@ sample.swift swap\n    var x = 0\n@@ with\nnone')
check "swap of lines with other indentation: message" 'sample.swift: no line holds "var x = 0", swap'"'"'s one line; line 4 holds it with other indentation' "$report"

report=$(run $'@@ sample.swift swap\n    var x = 0\n  var y = 0\n@@ with\nnone')
check "swap whose first line has other indentation: message" 'sample.swift: no line ends with "var x = 0", the first of swap'"'"'s 2; line 4 holds it with other indentation' "$report"

report=$(run $'@@ sample.swift swap\n  var x = 0\n    var y = 0\n@@ with\nnone')
check "swap whose second line has other indentation: message" "sample.swift: swap matches 1 of its 2 lines from line 4, then line 5 has other indentation" "$report"

report=$(run $'@@ sample.swift swap\nstruct Point {\n    var x = 0\n  var y = 0\n@@ with\nnone')
check "swap whose middle line has other indentation: message" "sample.swift: swap matches 1 of its 3 lines from line 3, then line 4 has other indentation" "$report"

report=$(run $'@@ sample.swift swap\n  var x = 0\n    var y\n@@ with\nnone')
check "swap whose last line stops inside a line with other indentation: message" "sample.swift: swap matches 1 of its 2 lines from line 4, then line 5 has other indentation" "$report"

printf '%s\n' 'func c() {' '  let x = 1 ' '  return x' > trailing.swift
report=$(run $'@@ trailing.swift swap\nfunc c() {\n  let x = 1\n  return x\n@@ with\nnone')
check "swap whose middle line has other trailing whitespace: message" "trailing.swift: swap matches 1 of its 3 lines from line 1, then line 2 has other trailing whitespace" "$report"

report=$(run $'@@ trailing.swift swap\nfunc c() {\n\tlet x = 1\n  return x\n@@ with\nnone')
check "swap whose middle line has other indentation and trailing whitespace: message" "trailing.swift: swap matches 1 of its 3 lines from line 1, then line 2 has other indentation and trailing whitespace" "$report"

printf '%s\n' 'a' 'b' 'a' 'b' > twice.txt
report=$(run $'@@ twice.txt swap\na\nb\n@@ with\nc')
check "swap of lines there twice: message" "twice.txt: swap's lines are there 2 times, first at lines 1 and 3; give more lines so that only one place has them" "$report"
check "swap of lines there twice left the file alone" "$(printf '%s\n' 'a' 'b' 'a' 'b')" "$(cat twice.txt)"

report=$(run $'@@ with\nx')
check "with and no swap: message" "block 1 line 1: with follows a swap header and its lines" "$report"

report=$(run '@@ sample.swift swap')
check "swap with no lines: message" "sample.swift: swap takes the lines to find under it, then @@ with and the lines to put in their place" "$report"

report=$(run $'@@ sample.swift swap\n  var x = 0\n  var y = 0\n@@ with\n  var x = 1\n@@ 4 var x\n  var x = 2')
check "swap of lines over a numbered edit: message" "$(printf '%s\n' 'sample.swift: swap overlaps 4' "$(held 1 2)")" "$report"

printf '%s\n' 'a' 'b' > swap
run '@@ read swap' > /dev/null
run $'@@ swap 1 a\nA' > /dev/null
check "a file named swap, edited by number" "$(printf '%s\n' 'A' 'b')" "$(cat swap)"

# $(cat) drops a file's trailing line breaks, so these checks end the file with a | to see its blank last lines.
printf '%s\n' 'a' 'b' > tail.txt
run '@@ read tail.txt' > /dev/null
run $'@@ tail.txt 2+\nc\n' > /dev/null
check "a spec that ends in a line break inserts a blank last line" "$(printf '%s\n' 'a' 'b' 'c' '' '|')" "$(cat tail.txt; echo '|')"

printf '%s\n' 'a' 'b' > tail.txt
run '@@ read tail.txt' > /dev/null
run $'@@ tail.txt 2+\nc\n\n' > /dev/null
check "two line breaks at the end insert two blank lines" "$(printf '%s\n' 'a' 'b' 'c' '' '' '|')" "$(cat tail.txt; echo '|')"

printf '%s\n' 'a' 'b' 'c' > tail.txt
run $'@@ tail.txt swap\nb\n@@ with\n' > /dev/null
check "with and one line break leave a blank line" "$(printf '%s\n' 'a' '' 'c' '|')" "$(cat tail.txt; echo '|')"

run $'@@ tail.txt 1~\na\nA\n' > /dev/null
check "a one-line swap ignores the line break at the end" "$(printf '%s\n' 'A' '' 'c' '|')" "$(cat tail.txt; echo '|')"

report=$(run $'@@ find tail.txt\nA\n')
check "a find ignores the line break at the end" "$(printf '%s\n' '== tail.txt' '1	A')" "$report"

run $'@@ write written.txt\nx\n' > /dev/null
check "a write ignores the line break at the end" "$(printf '%s\n' 'x' '|')" "$(cat written.txt; echo '|')"

fixture sample.swift
report=$(run $'@@ sample.swift swap\nvar x = 0\n  var y = 0\n@@ with\nvar x = 1\n  var y = 1')
check "swap from inside a line: report" "$(printf '%s\n' 'sample.swift:' $'2\t' $'3\tstruct Point {' $'4\t  var x = 1' $'5\t  var y = 1' $'6\t}' $'7\t')" "$report"
check "swap from inside a line keeps the indentation" "$(printf '%s\n' '  var x = 1' '  var y = 1')" "$(sed -n 4,5p sample.swift)"

report=$(run $'@@ sample.swift swap\nfunc main() {\n  print(\n@@ with\nfunc main() {\n  debugPrint(')
check "swap that stops inside a line: report" "$(printf '%s\n' 'sample.swift:' $'6\t}' $'7\t' $'8\tfunc main() {' $'9\t  debugPrint(Point())' $'10\t}')" "$report"
check "swap that stops inside a line: file" "  debugPrint(Point())" "$(sed -n 9p sample.swift)"

fixture sample.swift
report=$(run $'@@ sample.swift swap\nPoint()\n@@ with\nPoint(x: 1)')
check "swap of one line inside a line: report" "$(printf '%s\n' 'sample.swift:' $'7\t' $'8\tfunc main() {' $'9\t  print(Point(x: 1))' $'10\t}')" "$report"
check "swap of one line inside a line: file" "  print(Point(x: 1))" "$(sed -n 9p sample.swift)"

run $'@@ sample.swift swap\n Foundation' > /dev/null
check "swap with nothing to put in, inside a line" "$(printf '%s\n' 'import' '')" "$(sed -n 1,2p sample.swift)"

report=$(run $'@@ sample.swift swap\nstruct Point {\n')
check "a final line break under a swap, text below: report" "$(printf '%s\n' 'sample.swift: -1 from 4' $'1\timport' $'2\t' $'3\t  var x = 0' $'4\t  var y = 0')" "$report"
check "a final line break under a swap, text below: file" "$(printf '%s\n' 'import' '' '  var x = 0')" "$(sed -n 1,3p sample.swift)"

fixture sample.swift
run $'@@ sample.swift swap\nimport Foundation\n' > /dev/null
check "a final line break under a swap, a blank line below" "$(printf '%s\n' 'struct Point {')" "$(sed -n 1p sample.swift)"

printf '%s\n' a 'b c' '' d > part.txt
run $'@@ part.txt swap\na\nb\n' > /dev/null
check "a final line break under a swap that stops inside a line takes no blank line" "$(printf '%s\n' ' c' '' 'd')" "$(cat part.txt)"

{ seq 1 43; echo; seq 44 50; } > deep.txt
run $'@@ deep.txt swap\n43\n' > /dev/null
check "a final line break under a swap far down a file takes the blank line below" "$(printf '%s\n' 42 44 45)" "$(sed -n 42,44p deep.txt)"

report=$(run $'@@ sample.swift swap\nstruct Nowhere {\n')
check "a final line break under a swap that fits nowhere: message" 'sample.swift: no line holds "struct Nowhere {", swap'"'"'s one line' "$report"

printf '%s\n' 'aa ab aa' > pair.txt
report=$(run $'@@ pair.txt swap\naa\n@@ with\nb')
check "swap of one line there twice on a line: message" "pair.txt: swap's lines are there 2 times, first twice on line 1; give more text so that only one place has it" "$report"

printf '%s\n' 'one two' 'three' > part.txt
run $'@@ part.txt swap\ntwo\n@@ with\n2' > /dev/null
report=$(run $'@@ part.txt 1\nx')
check "a line a swap kept part of counts as read once its seam prints it" "$(printf '%s\n' 'x' 'three')" "$(cat part.txt)"

fixture sample.swift
run $'@@ sample.swift 1+\n// a\n// b' > /dev/null
before=$(cat sample.swift)
report=$(run $'@@ sample.swift 8-9\nx')
check "unguarded edit below moved lines: status" 1 $?
check "unguarded edit below moved lines: message" "sample.swift:8 needs guards or a new read: its number has not been shown since lines moved" "$report"
check "unguarded edit below moved lines: file untouched" "$before" "$(cat sample.swift)"
check "unguarded insertion below moved lines: message" "sample.swift:8 needs guards or a new read: its number has not been shown since lines moved" "$(run $'@@ sample.swift 8+\nx')"
check "unguarded insertion below moved lines, with another refusal: message" "$(printf '%s\n' 'sample.swift:1 expected "nope", found "import Foundation"' 'sample.swift:8 needs guards or a new read: its number has not been shown since lines moved')" "$(run $'@@ sample.swift 1 nope\nx\n@@ 8+\ny')"

run $'@@ sample.swift 6-7 var x ... var y\n  var p = 0' > /dev/null
check "guarded edit below moved lines" "$(printf '%s\n' 'struct Point {' '  var p = 0' '}')" "$(sed -n 5,7p sample.swift)"

run '@@ read sample.swift 8-9' > /dev/null
run $'@@ sample.swift 8-9\n// c' > /dev/null
check "unguarded edit after a new read" "$(printf '%s\n' '// c' '  print(Point())')" "$(sed -n 8,9p sample.swift)"

run $'@@ sample.swift 1\nimport AppKit' > /dev/null
check "unguarded edit above moved lines" "import AppKit" "$(sed -n 1p sample.swift)"

fixture sample.swift
run $'@@ sample.swift 1\nimport AppKit\n@@ 4+\n  var w = 0\n@@ 9\n  print(1)' > /dev/null
check "two unguarded edits in one call" "$(printf '%s\n' 'import AppKit' '' 'struct Point {' '  var x = 0' '  var w = 0' '  var y = 0' '}' '' 'func main() {' '  print(1)' '}')" "$(cat sample.swift)"

fixture sample.swift
run $'@@ sample.swift 3+\n  var a = 0' > /dev/null
run $'@@ sample.swift 4\n  var a = 1' > /dev/null
check "unguarded edit of inserted lines" "  var a = 1" "$(sed -n 4p sample.swift)"

fixture sample.swift
run $'@@ sample.swift swap\n  var x = 0\n@@ with\n  var x = 1' > /dev/null
run $'@@ sample.swift 4\n  var x = 2' > /dev/null
check "unguarded edit of a line a swap's seam printed" "  var x = 2" "$(sed -n 4p sample.swift)"

fixture sample.swift
run $'@@ sample.swift 4~\nvar x\nvar w' > /dev/null
run $'@@ sample.swift 4\n  var w = 1' > /dev/null
check "unguarded edit of a line swapped by number" "  var w = 1" "$(sed -n 4p sample.swift)"

fixture sample.swift
run $'@@ sample.swift *~\nvar x\nvar w' > /dev/null
run $'@@ sample.swift 4\n  var w = 1' > /dev/null
check "unguarded edit of a line swapped everywhere" "  var w = 1" "$(sed -n 4p sample.swift)"

fixture sample.swift
run $'@@ sample.swift swap\n  var x = 0\n@@ with\n  var a = 1\n  var b = 1\n  var c = 1\n  var d = 1\n  var e = 1' > /dev/null
report=$(run $'@@ sample.swift 6\n  var c = 2')
check "unguarded edit of a swapped line the seam left out: status" 1 $?
check "unguarded edit of a swapped line the seam left out: message" "sample.swift:6 needs guards or a new read: its number has not been shown since lines moved" "$report"

fixture sample.swift
report=$(run $'@@ sample.swift 1\nimport AppKit\n@@ 5\n  var y = 1')
check "seams that touch print each line once" "$(printf '%s\n' 'sample.swift:' $'1\timport AppKit' $'2\t' $'3\tstruct Point {' $'4\t  var x = 0' $'5\t  var y = 1' $'6\t}' $'7\t')" "$report"

fixture sample.swift
report=$(run $'@@ sample.swift 4\n  var a = 0\n  var b = 0\n  var c = 0\n  var d = 0\n  var e = 0')
check "a seam of 5 written lines" "$(printf '%s\n' 'sample.swift: +4 from 5' $'2\t' $'3\tstruct Point {' $'4\t  var a = 0' $'5\t  var b = 0' '...' $'7\t  var d = 0' $'8\t  var e = 0' $'9\t  var y = 0' $'10\t}')" "$report"
run $'@@ sample.swift 6\n  var c = 1' > /dev/null
check "unguarded edit of a written line the seam left out" "  var c = 1" "$(sed -n 6p sample.swift)"

fixture sample.swift
report=$(run '@@ sample.swift 4-5')
check "a seam of a cut" "$(printf '%s\n' 'sample.swift: -2 from 6' $'2\t' $'3\tstruct Point {' $'4\t}' $'5\t')" "$report"

fixture sample.swift
check "an insertion of no lines prints no seam" "ok" "$(run '@@ sample.swift 4+')"

fixture sample.swift
report=$(run $'@@ sample.swift 9\n  print(1)')
check "a seam of a replace that keeps the count" "$(printf '%s\n' 'sample.swift:' $'7\t' $'8\tfunc main() {' $'9\t  print(1)' $'10\t}')" "$report"

long=$(printf 'x%.0s' $(seq 1 400))
printf '%s\n' 'a' "$long" 'c' > long.txt
report=$(run $'@@ long.txt swap\na\n@@ with\nA')
check "a seam cuts a long line" "$(printf '%s\n' 'long.txt:' $'1\tA' "2	${long:0:300}..." $'3\tc')" "$report"
report=$(run $'@@ long.txt 2\ny')
check "a line a seam cut stays unread" "long.txt:2 was not read" "$report"
printf '%s\n' "a$long" 'b' > before.txt
run $'@@ before.txt swap\nx\nb\n@@ with\ny\nB' > /dev/null
check "a cut line a swap starts in stays unread" "before.txt:1 was not read" "$(run $'@@ before.txt 1 a\nz')"
printf '%s\n' 'a' "b$long" > after.txt
run $'@@ after.txt swap\na\nb\n@@ with\nA\nc' > /dev/null
check "a cut line a swap ends in stays unread" "after.txt:2 was not read" "$(run $'@@ after.txt 2 c\nz')"

printf '%s\n' "$long end" > kept.txt
run $'@@ kept.txt swap\nend\n@@ with\nEND' > /dev/null
check "a cut line a swap kept the start of stays unread" "kept.txt:1 was not read" "$(run $'@@ kept.txt 1 x\ny')"

printf '%s\n' "start $long" > kept.txt
run $'@@ kept.txt swap\nstart\n@@ with\nbegin' > /dev/null
check "a cut line a swap kept the end of stays unread" "kept.txt:1 was not read" "$(run $'@@ kept.txt 1 begin\ny')"

printf '%s\n' a b c > kept.txt
run "$(printf '@@ kept.txt swap\na\nb\n@@ with\nA%s\nB%s' "$long" "$long")" > /dev/null
run $'@@ kept.txt 1-2 A ... B\none\ntwo' > /dev/null
check "cut lines a swap wrote count as read" "$(printf '%s\n' one two c)" "$(cat kept.txt)"

mkdir -p seams
for number in $(seq -w 1 70); do printf '%s\n' 'a' 'b' > "seams/$number.txt"; done
report=$(run $'@@ find seams\n@@ % 0+\ntop')
check "seams stop at 200 lines" "... 4 more edits not shown" "$(tail -1 <<< "$report")"
check "seams stop at 200 lines: every file edited" "70" "$(cat seams/*.txt | grep -c '^top$')"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
threeSwaps=$'@@ hold.txt swap\none\n@@ with\nONE\n@@ swap\ntw0\n@@ with\nTWO\n@@ swap\nthree\n@@ with\nTHREE'
report=$(run "$threeSwaps")
check "held: status" 1 $?
check "held: message" "$(printf '%s\n' 'hold.txt: no line holds "tw0", swap'"'"'s one line' "$(held 2 3)")" "$report"
check "held: file untouched" "$(printf '%s\n' 'one' 'two' 'three' 'four' 'five')" "$(cat hold.txt)"
run $'@@ again\n@@ hold.txt swap\ntwo\n@@ with\nTWO' > /dev/null
check "again runs the held edits with the corrected one" "$(printf '%s\n' 'ONE' 'TWO' 'THREE' 'four' 'five')" "$(cat hold.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
report=$(as "" "$threeSwaps")
minted=$(sed -n 's/.* held under key \([a-z0-9]*\): .*/\1/p' <<< "$report")
check "held without a key names a key" "4" "${#minted}"
as "$minted" $'@@ again\n@@ hold.txt swap\ntwo\n@@ with\nTWO' > /dev/null
check "again under the key a refusal named" "$(printf '%s\n' 'ONE' 'TWO' 'THREE' 'four' 'five')" "$(cat hold.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
run "$threeSwaps" > /dev/null
run '@@ read hold.txt' > /dev/null
run $'@@ again\n@@ hold.txt swap\ntwo\n@@ with\nTWO' > /dev/null
check "a read leaves the held edits" "$(printf '%s\n' 'ONE' 'TWO' 'THREE' 'four' 'five')" "$(cat hold.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
run "$threeSwaps" > /dev/null
run $'@@ hold.txt $+\nsix' > /dev/null
report=$(run '@@ again')
check "an edit call drops the held edits" "@@ again has no held edits: it follows a refused call under your key" "$report"

check "again with no key" "@@ again needs your key" "$(as "" '@@ again')"
fresh=$(as "" '@@ read seed.txt' | head -1)
check "again under a key that holds nothing" "@@ again has no held edits: it follows a refused call under your key" "$(as "${fresh#key }" '@@ again')"
check "again after another header" "block 1 line 2: again goes first in its spec" "$(run $'@@ read hold.txt\n@@ again')"
printf 'a\n' > again
printf 'b\n' > with
run $'@@ read again\n@@ read with\n@@ again 1 a\nA\n@@ with 1 b\nB' > /dev/null
check "files named again and with take edits" "$(printf '%s\n' A B)" "$(cat again with)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
run $'@@ hold.txt swap\none\n@@ with\nONE\n@@ swap\ntw0\n@@ with\nTWO\n@@ swap\nthr3e\n@@ with\nTHREE' > /dev/null
report=$(run $'@@ again\n@@ hold.txt swap\ntwo\n@@ with\nTWO\n@@ swap\nthr3e\n@@ with\nTHREE')
check "a refused again holds what passed" "$(printf '%s\n' 'hold.txt: no line holds "thr3e", swap'"'"'s one line' "$(held 2 3)")" "$report"
run $'@@ again\n@@ hold.txt swap\nthree\n@@ with\nTHREE' > /dev/null
check "a second again finishes the job" "$(printf '%s\n' 'ONE' 'TWO' 'THREE' 'four' 'five')" "$(cat hold.txt)"

report=$(run $'@@ hold.txt swap\nnope\n@@ with\nz')
check "a call with every edit refused holds nothing" 'hold.txt: no line holds "nope", swap'"'"'s one line' "$report"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
report=$(run $'@@ missing.txt swap\nx\n@@ with\ny\n@@ hold.txt swap\none\n@@ with\nONE')
check "a file that cannot be read refuses its edits" "$(printf '%s\n' 'missing.txt: cannot read' "$(held 1 2)")" "$report"
run '@@ again' > /dev/null
check "again alone runs the held edits" "ONE" "$(head -1 hold.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
report=$(run $'@@ hold.txt swap\none\ntwo\n@@ with\nX\n@@ swap\ntwo\n@@ with\nY')
check "of two edits that overlap the later is refused" "$(printf '%s\n' 'hold.txt: swap overlaps swap' "$(held 1 2)")" "$report"
run '@@ again' > /dev/null
check "of two edits that overlap the earlier is held" "$(printf '%s\n' 'X' 'three' 'four' 'five')" "$(cat hold.txt)"

printf '%s\n' 'one' 'two' > hold.txt
report=$(run $'@@ hold.txt swap\none\n@@ with\nONE\n@@ write heldwrite.txt\nnew\n@@ hold.txt swap\nnope\n@@ with\nz')
check "a write between two edits is held as an edit of its own" "$(printf '%s\n' 'hold.txt: no line holds "nope", swap'"'"'s one line' "$(held 2 3)")" "$report"
run '@@ again' > /dev/null
check "again runs a held write" "new" "$(cat heldwrite.txt)"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
run $'@@ find hold.txt\none\n@@ % :~\none\nuno\n@@ hold.txt swap\nnope\n@@ with\nz' > /dev/null
printf '%s\n' 'won' 'two' 'three' 'four' 'five' > hold.txt
report=$(run '@@ again')
check "a held :~ checks its find again" "hold.txt:1 changed since the find; find again" "$report"

printf '%s\n' 'one' 'two' 'three' 'four' 'five' > hold.txt
run '@@ read hold.txt' > /dev/null
run $'@@ hold.txt 2\nTWO\n@@ swap\nnope\n@@ with\nz' > /dev/null
run '@@ again' > /dev/null
check "a held numbered edit keeps its numbers" "TWO" "$(sed -n 2p hold.txt)"

gapFile() {
  printf '%s\n' 'func a() {' '  one' '  two' '}' '' 'func b() {' '  three' '}' > gap.swift
}

gapFile
report=$(run $'@@ gap.swift swap\nfunc a() {\n@@ ...\n}\n@@ with\nfunc a() {}')
check "a gap replaces a function: report" "$(printf '%s\n' 'gap.swift: -3 from 5' 'gap.swift: @@ ... took lines 2-3' $'1\tfunc a() {}' $'2\t' $'3\tfunc b() {')" "$report"
check "a gap takes the nearer place below" "$(printf '%s\n' 'func a() {}' '' 'func b() {' '  three' '}')" "$(cat gap.swift)"

gapFile
run $'@@ gap.swift swap\nfunc a() {\n@@ ...\n}' > /dev/null
check "a gap with no with removes a function" "$(printf '%s\n' '' 'func b() {' '  three' '}')" "$(cat gap.swift)"

gapFile
report=$(run $'@@ gap.swift swap\n  one\n@@ ...\n  two\n@@ with\n  both')
check "a gap between lines that touch" "gap.swift: @@ ... took no lines" "$(sed -n 2p <<< "$report")"

gapFile
report=$(run $'@@ gap.swift swap\n  one\n@@ ...\n}\n@@ with\nX')
check "a gap that takes one line" "$(printf '%s\n' 'gap.swift: -2 from 5' 'gap.swift: @@ ... took line 3' $'1\tfunc a() {' $'2\tX' $'3\t' $'4\tfunc b() {')" "$report"

gapFile
check "lines above a gap there twice" "gap.swift: the lines above swap's @@ ... are there 2 times, first at lines 4 and 8; give more of them" "$(run $'@@ gap.swift swap\n}\n@@ ...\nfunc b() {')"
check "nothing below a gap fits" 'gap.swift: swap'"'"'s lines above @@ ... are at line 6, and nothing below fits the lines under it, the first of which is "nothing"' "$(run $'@@ gap.swift swap\nfunc b() {\n@@ ...\nnothing')"
check "two gaps" "block 1 line 5: swap takes one @@ ..." "$(run $'@@ gap.swift swap\na\n@@ ...\nb\n@@ ...\nc')"
check "a gap with nothing above it" "block 1 line 2: swap needs a line above its @@ ... and one below it" "$(run $'@@ gap.swift swap\n@@ ...\nb')"
check "a gap with nothing below it" "gap.swift: swap needs a line above its @@ ... and one below it" "$(run $'@@ gap.swift swap\na\n@@ ...\n')"
check "a gap under with" "block 1 line 5: @@ ... goes between the lines of a swap" "$(run $'@@ gap.swift swap\na\n@@ with\nb\n@@ ...\nc')"
check "a gap under a numbered header" "block 1 line 3: @@ ... goes between the lines of a swap" "$(run $'@@ gap.swift 1\na\n@@ ...\nb')"
run $'@@ gap.swift swap\nfunc b() {\n@@ with\n\\@@ ...' > /dev/null
check "a text line \\@@ ... is written @@ ..." "@@ ..." "$(sed -n 6p gap.swift)"

calls() {
  mkdir -p calls
  printf '%s\n' 'let a = old(1)' 'let b = keep(2)' > calls/one.swift
  printf '%s\n' 'let c = old(3)' > calls/two.swift
  printf '%s\n' 'unrelated' > calls/other.txt
  run $'@@ find calls\nold(' > /dev/null
}

calls
report=$(run $'@@ % :~\nold\nnew')
check "% in the call after a find: report" '% is find "old(" in calls: 2 lines in 2 files' "$report"
check "% in the call after a find: files" "$(printf '%s\n' 'let a = new(1)' 'let b = keep(2)' 'let c = new(3)')" "$(cat calls/one.swift calls/two.swift)"

report=$(run $'@@ % *~\nnew\nnewer')
check "% after its find was used: status" 1 $?
check "% after its find was used: message" "% needs a find before it, in this call or an earlier one under your key; the last one was used" "$report"

fresh=$(as "" '@@ read seed.txt' | head -1)
report=$(as "${fresh#key }" $'@@ % *~\na\nb')
check "% under a fresh key" "% needs a find before it, in this call or an earlier one under your key" "$report"

report=$(as "" $'@@ % *~\na\nb')
check "% with no key" "% needs a find before it, in this call or an earlier one under your key" "$report"

calls
printf '%s\n' 'let a = other(1)' 'let b = keep(2)' > calls/one.swift
report=$(run $'@@ % :~\nold\nnew')
check "% after its file changed: status" 1 $?
check "% after its file changed: message" "$(printf '%s\n' '% is find "old(" in calls: 2 lines in 2 files' 'calls/one.swift:1 changed since the find; find again')" "$report"
check "% after its file changed: other file untouched" "let c = old(3)" "$(cat calls/two.swift)"

calls
run $'@@ calls/other.txt swap\nunrelated\n@@ with\nchanged' > /dev/null
run $'@@ calls/one.swift swap\nabsent\n@@ with\nx' > /dev/null
run $'@@ % :~\nold\nnew' > /dev/null
check "a find survives an edit of another file and a failed edit" "$(printf '%s\n' 'let a = new(1)' 'let b = keep(2)' 'let c = new(3)')" "$(cat calls/one.swift calls/two.swift)"

mkdir -p listed
printf '%s\n' 'a' 'b' > listed/one.txt
printf 'x' > listed/two.txt
printf 'bin\0ary' > listed/three.bin
report=$(run '@@ find listed')
check "a find with no text lists files" "$(printf '%s\n' '== listed/one.txt (2 lines)' '== listed/three.bin (binary)' '== listed/two.txt (1 line)')" "$report"
check "a find with no text and a final line break lists files" "$report" "$(run $'@@ find listed\n')"

mkdir -p ends
printf 'a\n' > ends/1.txt
printf 'b\n' > ends/2.txt
printf 'c\n' > ends/3.txt
report=$(run $'@@ find ends\n@@ % 0+\n// top\n@@ % $+\n// end')
check "% 0+ and % \$+ after a listing: report" "$(printf '%s\n' '== ends/1.txt (1 line)' '== ends/2.txt (1 line)' '== ends/3.txt (1 line)' 'ends/1.txt: +1 from 1' $'1\t// top' $'2\ta' $'3\t// end' 'ends/2.txt: +1 from 1' $'1\t// top' $'2\tb' $'3\t// end' 'ends/3.txt: +1 from 1' $'1\t// top' $'2\tc' $'3\t// end')" "$report"
check "% 0+ and % \$+ after a listing: files" "$(printf '%s\n' '// top' 'a' '// end' '// top' 'b' '// end' '// top' 'c' '// end')" "$(cat ends/1.txt ends/2.txt ends/3.txt)"

run $'@@ find ends\n// end\n@@ % 0+\n// first\n@@ % $+\n// last' > /dev/null
check "% 0+ and % \$+ after a find with text" "$(printf '%s\n' '// first' '// top' 'a' '// end' '// last')" "$(cat ends/1.txt)"

run '@@ find ends' > /dev/null
report=$(run $'@@ % $+\n// later')
check "% after a listing in an earlier call" "% is find in ends: 3 files" "$(head -1 <<< "$report")"
check "% after a listing in an earlier call: seams" "$(printf '%s\n' 'ends/1.txt:' $'4\t// end' $'5\t// last' $'6\t// later')" "$(sed -n 2,5p <<< "$report")"

printf 'a\n' > append1.txt
printf 'a' > append2.txt
: > append3.txt
report=$(run $'@@ append1.txt $+\nz')
check "\$+ prints its seam" "$(printf '%s\n' 'append1.txt:' $'1\ta' $'2\tz')" "$report"
check "\$+ on a file with a final line break" "$(printf '%s\n' 'a' 'z' '|')" "$(cat append1.txt; echo '|')"
run $'@@ append2.txt $+\nz' > /dev/null
check "\$+ on a file without a final line break" "$(printf 'a\nz|')" "$(cat append2.txt; echo '|')"
run $'@@ append3.txt $+\nz' > /dev/null
check "\$+ on an empty file" "$(printf '%s\n' 'z' '|')" "$(cat append3.txt; echo '|')"

report=$(run $'@@ find listed\n@@ % :~\na\nb')
check "% :~ after a listing: status" 1 $?
check "% :~ after a listing: message" "%: :~ needs a find with text" "$(tail -1 <<< "$report")"

report=$(run $'@@ append1.txt $+ a\nz')
check "\$+ with a guard" 'block 1 line 1: $+ takes no guard' "$report"
check "0+ with a guard" 'block 1 line 1: 0+ takes no guard' "$(run $'@@ append1.txt 0+ a\nz')"

report=$(run '@@ find/ listed')
check "find/ with no text" "block 1 line 1: find takes its text on the one line after it" "$report"
check "find with two lines of text" "block 1 line 1: find takes its text on the one line after it" "$(run $'@@ find listed\na\nb')"
check "find/ without a place" "block 1 line 1: find needs a place to look" "$(run $'@@ find/\nPoint')"

report=$(run '@@ find listed +2')
check "a listing with +N" "block 1 line 1: find with +N takes its text on the line after it" "$report"

report=$(run '@@ find listed +block')
check "a listing with +block" "block 1 line 1: find with +block takes its text on the line after it" "$report"
check "a + without a short count is part of the place" "$(printf '%s\n' 'listed +: no such file or folder' 'listed +99999999999999999999: no such file or folder')" "$(run '@@ find listed +'; run '@@ find listed +99999999999999999999')"

mkdir -p ignoring/.git ignoring/out ignoring/src/gen ignoring/kept
printf '%s\n' '# built files' 'out/' '*.log' '/src/gen' '!keep.log' > ignoring/.gitignore
printf 'c.txt\n' > ignoring/kept/.gitignore
printf 'needle\n' | tee ignoring/out/a.txt ignoring/src/gen/b.txt ignoring/src/c.txt ignoring/kept/c.txt ignoring/trace.log > ignoring/keep.log

check "find skips what a .gitignore names" "$(printf '%s\n' '== ignoring/keep.log' $'1\tneedle' '== ignoring/src/c.txt' $'1\tneedle')" "$(run $'@@ find ignoring\nneedle')"
check "find below a folder follows the .gitignore above it" "$(printf '%s\n' '== ignoring/src/c.txt' $'1\tneedle')" "$(run $'@@ find ignoring/src\nneedle')"
check "find in an ignored folder named as the place" "$(printf '%s\n' '== ignoring/out/a.txt' $'1\tneedle')" "$(run $'@@ find ignoring/out\nneedle')"
check "a pattern skips what a .gitignore names" "== ignoring/keep.log (1 line)" "$(run '@@ find ignoring/*.log')"
check "an ignored file named as the place" "$(printf '%s\n' '== ignoring/trace.log' $'1\tneedle')" "$(run $'@@ find ignoring/trace.log\nneedle')"

mkdir -p blocks
printf '%s\n' 'import Foundation' '' 'struct Point {' '  var x = 0' '  var y = 0' '}' '' 'func main() {' '  if ready {' '    print(Point())' '  }' '}' > blocks/shape.swift
printf '%s\n' 'void draw()' '{' '  line();' '}' '' 'static bool walk(' '    int depth' ') {' '  return depth > 0;' '}' > blocks/shape.cpp
{ echo 'func long() {'; for number in $(seq 1 45); do echo "  step$number()"; done; printf '%s\n' '  if ready {' '    target()' '  }' '}'; } > blocks/long.swift

check "+block prints the block around a match" "$(printf '%s\n' '== blocks/shape.swift' $'8\tfunc main() {' $'9\t  if ready {' $'10\t    print(Point())' $'11\t  }' $'12\t}')" "$(run $'@@ find blocks/shape.swift +block\nprint(')"
check "+block on a line that opens a block" "$(printf '%s\n' '== blocks/shape.swift' $'3\tstruct Point {' $'4\t  var x = 0' $'5\t  var y = 0' $'6\t}')" "$(run $'@@ find blocks/shape.swift +block\nstruct')"
check "+block on a line outside any block" "$(printf '%s\n' '== blocks/shape.swift' $'1\timport Foundation')" "$(run $'@@ find blocks/shape.swift +block\nimport')"
check "+block prints two matches in one block once" "$(printf '%s\n' '== blocks/shape.swift' $'3\tstruct Point {' $'4\t  var x = 0' $'5\t  var y = 0' $'6\t}')" "$(run $'@@ find blocks/shape.swift +block\nvar ')"
check "+block takes in a brace on its own line" "$(printf '%s\n' '== blocks/shape.cpp' $'1\tvoid draw()' $'2\t{' $'3\t  line();' $'4\t}')" "$(run $'@@ find blocks/shape.cpp +block\nline()')"
check "+block takes in a signature of several lines" "$(printf '%s\n' '== blocks/shape.cpp' $'6\tstatic bool walk(' $'7\t    int depth' $'8\t) {' $'9\t  return depth > 0;' $'10\t}')" "$(run $'@@ find blocks/shape.cpp +block\nreturn')"
check "+block keeps to the largest block within its limit" "$(printf '%s\n' '== blocks/long.swift' $'47\t  if ready {' $'48\t    target()' $'49\t  }')" "$(run $'@@ find blocks/long.swift +block\ntarget')"
check "+block prints a line alone when its block is past the limit" "$(printf '%s\n' '== blocks/long.swift' $'6\t  step5()')" "$(run $'@@ find blocks/long.swift +block\nstep5()')"

{ echo 'func chain() {'; for number in $(seq 1 45); do echo "  step$number()"; done; printf '%s\n' '  if first {' '    one()' '  } else if second {' '    two()' '  } else {' '    three()' '  }' '}'; } > blocks/chain.swift
check "+block prints one branch of a long chain" "$(printf '%s\n' '== blocks/chain.swift' $'49\t  } else if second {' $'50\t    two()' $'51\t  } else {')" "$(run $'@@ find blocks/chain.swift +block\ntwo()')"

run $'@@ blocks/shape.swift 10\n    print(Point(), terminator: "")' > /dev/null
check "a +block's lines count as read" '    print(Point(), terminator: "")' "$(sed -n 10p blocks/shape.swift)"

mkdir -p many

for number in $(seq 1 201); do
  printf 'x\n' > "many/$number.txt"
done

report=$(run $'@@ find many\n@@ % 0+\ntop')
check "% 0+ past the listing's limit: status" 1 $?
check "% 0+ past the listing's limit: message" "%: 0+ needs every file of the find printed, and 1 of 201 were not; narrow the find" "$(tail -1 <<< "$report")"
check "% 0+ past the listing's limit: files untouched" "x" "$(cat many/1.txt)"

mkdir -p crowd

for number in $(seq 1 400); do
  printf 'x %s\n' "$number" > "crowd/$number.txt"
done

report=$(run $'@@ find crowd\nx')
expected=$(ls crowd | LC_ALL=C sort | head -200 | while read -r name; do printf '== crowd/%s\n1\tx %s\n' "$name" "${name%.txt}"; done)
check "a find over many files prints them in their order" "$(printf '%s\n' "$expected" '... 200 more lines in 200 files')" "$report"

report=$(run '@@ find crowd')
expected=$(ls crowd | LC_ALL=C sort | head -200 | sed 's/.*/== crowd\/& (1 line)/')
check "a listing of many files prints them in their order" "$(printf '%s\n' "$expected" '... 200 more files')" "$report"

mkdir -p stuck
printf 'ab\n' > stuck/1.txt
printf '%s\n' 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaac b' > stuck/2.txt
printf 'ab\n' > stuck/3.txt
report=$(run $'@@ find/ stuck\n(a+)+b')
check "a find regex that gives up: status" 1 $?
check "a find regex that gives up: message" "$(printf '%s\n' '== stuck/1.txt' '1	ab' 'stuck/2.txt: find regex failed')" "$(sed 's/ regex failed.*/ regex failed/' <<< "$report")"

printf '%s\n' x "$(printf 'a%.0s' {1..20000})bc" > long.txt
check "a find regex that is quadratic on a long line gives up on it" 'long.txt: find regex failed: too many steps on line 2' "$(run $'@@ find/ long.txt\na[^b]*c')"

# Twelve files of 9 MB that each match hold more text than a find keeps waiting, so its threads have to pause for the reply to catch up.
mkdir -p heavy
{ yes "$(printf '%0200d' 0)" | head -n 45000; echo needle; } > heavy/01.txt

for number in $(seq -w 2 12); do
  cp heavy/01.txt "heavy/$number.txt"
done

report=$(run $'@@ find heavy\nneedle')
expected=$(for number in $(seq -w 1 12); do printf '== heavy/%s.txt\n45001\tneedle\n' "$number"; done)
check "a find over more text than it keeps waiting prints the files in their order" "$expected" "$report"
rm -rf heavy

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

printf '%s\n' 'one' 'two' > first.txt
printf '%s\n' 'one' 'two' > second.txt
run $'@@ first.txt swap\none\n@@ with\nONE\n@@ read second.txt\n@@ swap\ntwo\n@@ with\nTWO' > /dev/null
check "a header with no path after a read: the file edited before" "$(printf '%s\n' 'ONE' 'two')" "$(cat first.txt)"
check "a header with no path after a read: the file read" "$(printf '%s\n' 'one' 'TWO')" "$(cat second.txt)"

report=$(run $'@@ first.txt swap\nONE\n@@ with\none\n@@ find second.txt\nTWO\n@@ swap\nTWO\n@@ with\ntwo')
check "a header with no path after a find" "block 1 line 7: no file named yet" "$report"

report=$(run $'@@ write third.txt\nbody\n@@ $+\nmore')
check "a header with no path after a write" "third.txt is both written and edited" "$report"

report=$(run $'@@ find first.txt\nONE\n@@ write %\nnew')
check "write to %" "block 1 line 3: write needs a file" "$report"
check "write to %: file untouched" "$(printf '%s\n' 'ONE' 'two')" "$(cat first.txt)"
check "write without a file" "block 1 line 1: write needs a file" "$(run $'@@ write\nnew')"
check "a file written twice, with a find between" "block 1 line 5: rewritten.txt is written twice" "$(run $'@@ write rewritten.txt\na\n@@ find first.txt\nONE\n@@ write rewritten.txt\nb')"

# One link that leads nowhere among 40 files: the walk has to pass it and still give every file.
mkdir -p linked

for number in $(seq 1 40); do
  printf 'x\n' > "linked/$number.txt"
done

ln -s nowhere linked/broken
ln -s nowhere linked/0
report=$(run '@@ find linked')
check "a find walks past a link that leads nowhere" 40 "$(grep -c '^== ' <<< "$report")"

# A folder nested past the longest path the system takes cannot be opened by its path, which is no reason a caller can do nothing about.
mkdir -p deep
long=$(printf 'd%.0s' $(seq 1 200))
(cd deep && for depth in $(seq 1 25); do mkdir "$long" && cd "$long" || exit; done)
printf 'x\n' > deep/top.txt
report=$(run '@@ find deep')
check "a find over a folder it cannot list: status" 1 $?
check "a find over a folder it cannot list: message" 1 "$(grep -c 'cannot list' <<< "$report")"

printf 'left right\n' > exchange.txt
report=$(run $'@@ exchange.txt *~\nleft\nright\n@@ *~\nright\nleft')
check "two *~ each read the file as it was: report" "exchange.txt: 1 swapped, 1 swapped" "$report"
check "two *~ each read the file as it was: file" "right left" "$(cat exchange.txt)"

report=$(run $'@@ exchange.txt *~\nright\nA\n@@ *~\nght l\nB')
check "two *~ on the same text: status" 1 $?
check "two *~ on the same text: message" "$(printf '%s\n' 'exchange.txt:1 *~ "ght l" overlaps *~ "right"' "$(held 1 2)")" "$report"

printf '%s\n' 'a' 'b' > keep.txt
run $'@@ keep.txt swap\na\n@@ with\nA\n@@ swap\nmissing\n@@ with\nB' > /dev/null
run $'@@ again\n@@ read nowhere.txt' > /dev/null
check "@@ again with a read that fails: status" 1 $?
run $'@@ again\n@@ keep.txt swap\nb\n@@ with\nB' > /dev/null
check "held edits outlast a call that failed before its edits: status" 0 $?
check "held edits outlast a call that failed before its edits: file" "$(printf '%s\n' 'A' 'B')" "$(cat keep.txt)"

# A server whose soft limit on open files is under the count of folders it locks has to lift it.
mkdir -p wide

for number in $(seq 1 120); do
  mkdir "wide/$number"
  printf 'alpha\n' > "wide/$number/file.txt"
done

call=$(jq -cn --arg spec $'@@ find wide\nalpha\n@@ % *~\nalpha\nomega' '{jsonrpc: "2.0", id: 1, method: "tools/call", params: {name: "tool", arguments: {spec: [$spec]}}}')
check "an edit in more folders than the soft limit on open files" false "$( (ulimit -S -n 64; "$tool" <<< "$call") | jq '.result.isError')"
check "an edit in more folders than the soft limit on open files: file" "omega" "$(cat wide/120/file.txt)"

printf '%s\n' 'a' '' 'b' > blank.txt
report=$(run $'@@ find/ blank.txt\n^\\s*$')
check "find/ with a regex that matches empty text" "$(printf '%s\n' '== blank.txt' $'2\t')" "$report"

printf '%s\n' 'foo(1)' 'bar_baz(2)' > named.txt
report=$(run $'@@ find/ named.txt\n[\\p{L}_][\\p{L}\\d_]*\\(')
check "find/ with a property class in a set" "$(printf '%s\n' '== named.txt' $'1\tfoo(1)' $'2\tbar_baz(2)')" "$report"

printf '%s\n' 'a' 'b' > spaced.txt
run $'@@ spaced.txt swap \na\n@@ with \nA' > /dev/null
check "a header with a space at its end" "$(printf '%s\n' 'A' 'b')" "$(cat spaced.txt)"
run $'@@  read spaced.txt  1-2\n@@ spaced.txt  2  b\nB' > /dev/null
check "a header with two spaces between its words" "$(printf '%s\n' 'A' 'B')" "$(cat spaced.txt)"

for number in $(seq 1 30); do
  echo "alpha $number"
done > typo.txt

run $'@@ find typo.txt\nalpha' > /dev/null
report=$(run $'@@ % :~\nAlpha\nbeta')
check "% :~ that fits no line stops after ten: status" 1 $?
check "% :~ that fits no line stops after ten: lines" 12 "$(wc -l <<< "$report" | tr -d ' ')"
check "% :~ that fits no line stops after ten: message" "%: :~ fits none of those 10 lines, and its other lines were not checked" "$(tail -1 <<< "$report")"

mkdir -p gone
for number in $(seq -w 1 11); do printf 'a\n' > "gone/$number.txt"; done
run '@@ find gone' > /dev/null
rm gone/0*.txt gone/10.txt
report=$(run $'@@ % $+\nz')
check "% \$+ refused in ten files names no :~" "gone/10.txt: cannot read" "$(tail -1 <<< "$report")"

printf '%s\n' '# Title' '````' '```' '# not a heading' '```' '````' '   ## Indented' '## Real' > fences.md
report=$(run '@@ read fences.md outline')
check "a Markdown outline with a fence inside a longer one" "$(printf '%s\n' $'1\t# Title' $'7\t   ## Indented' $'8\t## Real' '8 lines')" "$report"

printf '%s\n' foo x foo '' y > twice.txt
report=$(run $'@@ twice.txt swap\nfoo\n')
check "a final line break picks no place for a swap: status" 1 $?
check "a final line break picks no place for a swap: message" "twice.txt: swap's lines are there 2 times, first at lines 1 and 3; give more text so that only one place has it" "$report"
check "a final line break picks no place for a swap: file" "$(printf '%s\n' foo x foo '' y)" "$(cat twice.txt)"

printf '%s\n' a b end c end '' z > gap.txt
run $'@@ gap.txt swap\na\n@@ ...\nend\n' > /dev/null
check "a final line break under @@ ... takes the nearest end" "$(printf '%s\n' c end '' z)" "$(cat gap.txt)"

printf '%s\n' a '' b > oneblank.txt
run $'@@ oneblank.txt swap\n' > /dev/null
check "a swap of the one blank line a final line break makes" "$(printf '%s\n' a b)" "$(cat oneblank.txt)"

printf '%s\n' 'café' '😀!' 'é' 'caf' > accents.txt
run '@@ read accents.txt' > /dev/null
report=$(run $'@@ accents.txt *~/\n[é]\ne')
check "a regex set holds a character of two bytes: report" "accents.txt: 2 swapped" "$(head -1 <<< "$report")"
check "a regex set holds a character of two bytes: file" "$(printf '%s\n' cafe '😀!' e caf)" "$(cat accents.txt)"
run $'@@ accents.txt 2~/\n^.\nX' > /dev/null
check "a regex dot takes a character of four bytes" "X!" "$(sed -n 2p accents.txt)"

printf '%s\n' 'é' 'ab' 'caf' > dots.txt
check "find/ dot takes a character of two bytes" "$(printf '%s\n' '== dots.txt' $'1\té')" "$(run $'@@ find/ dots.txt\n^.$')"
check "find/ needs no character a quantifier makes optional" "$(printf '%s\n' '== dots.txt' $'3\tcaf')" "$(run $'@@ find/ dots.txt\ncafé?')"

printf 'a\xff\xc3b\n' > broken.txt
run '@@ read broken.txt' > /dev/null
run $'@@ broken.txt *~/\n.b\n[$&]' > /dev/null
check "a regex keeps bytes that are not UTF-8" "61ff5bc3625d0a" "$(xxd -p broken.txt)"

head -c 1000000 /dev/zero | tr '\0' a > long.txt
echo >> long.txt
started=$SECONDS
report=$(run $'@@ find/ long.txt\na.*b')
check "find/ on a long line that lacks a later run: reply" 'no line holds "a.*b"' "$report"
check "find/ on a long line that lacks a later run: quick" 1 $((SECONDS - started < 5))

printf 'b%s\n' "$(head -c 20000 /dev/zero | tr '\0' a)" > backwards.txt
check "find/ needs its runs in order" 'no line holds "a.*b"' "$(run $'@@ find/ backwards.txt\na.*b')"

printf 'a\nb' > open.txt
run '@@ read open.txt' > /dev/null
run '@@ open.txt 2 b' > /dev/null
check "deleting the last line of a file with no final line break keeps the one above" "610a" "$(xxd -p open.txt)"

printf 'a\r\nb' > open.txt
run '@@ read open.txt' > /dev/null
run '@@ open.txt 2 b' > /dev/null
check "deleting the last line of a CRLF file with no final line break keeps the one above" "610d0a" "$(xxd -p open.txt)"

printf 'a\nb' > open.txt
run '@@ read open.txt' > /dev/null
run $'@@ open.txt 2 b\nB' > /dev/null
check "replacing the last line of a file with no final line break leaves it without" "610a42" "$(xxd -p open.txt)"

run '@@ read open.txt' > /dev/null
report=$(run $'@@ open.txt *~\nB\n')
check "emptying the last line of a file with no final line break keeps the line: file" "610a0a" "$(xxd -p open.txt)"
check "emptying the last line of a file with no final line break keeps the line: lines" "$(printf '%s\n' $'1\ta' $'2\t')" "$(run '@@ read open.txt')"

printf 'a' > open.txt
run $'@@ open.txt $+\n' > /dev/null
check "a blank line added to a file with no final line break" "610a0a" "$(xxd -p open.txt)"

printf '%s\n' one two > ends.txt
run '@@ read ends.txt' > /dev/null
run $'@@ ends.txt $+\nEND\n@@ 2+ two\nMID' > /dev/null
check "\$+ goes after N+ of the last line" "$(printf '%s\n' one two MID END)" "$(cat ends.txt)"

printf '%s\n' a b > 'Season 1 recap.txt'
run '@@ read Season 1 recap.txt' > /dev/null
run $'@@ Season 1 recap.txt 2 b\nX' > /dev/null
check "an edit of a file whose name holds a number" "$(printf '%s\n' a X)" "$(cat 'Season 1 recap.txt')"

printf '%s\n' n > notes
printf '%s\n' a b > 'notes 2'
check "a read of a file whose name ends in a number" "$(printf '%s\n' $'1\ta' $'2\tb')" "$(run '@@ read notes 2')"
run $'@@ notes 2 swap\nb\n@@ with\nB' > /dev/null
check "a swap of a file whose name ends in a number" "$(printf '%s\n' a B)" "$(cat 'notes 2')"

printf 'a\r\nb\r\n' > crlfspec.txt
printf 'a\nb\n' > lfspec.txt
run $'@@ read crlfspec.txt\r\n@@ read lfspec.txt' > /dev/null
run $'@@ crlfspec.txt 1 a\r\nA\r\n@@ lfspec.txt 1 a\r\nA\r\n@@ swap\r\nb\r\n@@ with\r\nB' > /dev/null
check "a spec with CRLF line breaks writes none of its CRs to a CRLF file" "410d0a620d0a" "$(xxd -p crlfspec.txt)"
check "a spec with CRLF line breaks writes none of its CRs to an LF file, and its swaps match" "410a420a" "$(xxd -p lfspec.txt)"

printf '\xef\xbb\xbfimport x\nb\n' > bom.txt
check "a read leaves out the byte order mark" "$(printf '%s\n' $'1\timport x' $'2\tb')" "$(run '@@ read bom.txt')"
check "a find/ anchored at the start of line 1 skips the byte order mark" "$(printf '%s\n' '== bom.txt' $'1\timport x')" "$(run $'@@ find/ bom.txt\n^import')"
run $'@@ bom.txt 1 import\nimport y\n@@ 0+\ntop' > /dev/null
check "a guard on line 1 and 0+ go after the byte order mark" "efbbbf746f700a696d706f727420790a620a" "$(xxd -p bom.txt)"
printf '\xef\xbb\xbf' > bomonly.txt
run '@@ read bomonly.txt' > /dev/null
run $'@@ bomonly.txt 0+\ntop' > /dev/null
check "a line added to a file holding only a byte order mark ends with a line break" "efbbbf746f700a" "$(xxd -p bomonly.txt)"

printf '\xef\xbb\xbf# Title\n\ntext\n## Part\n' > bom.md
check "a Markdown outline takes a heading on line 1 after a byte order mark" "$(printf '%s\n' $'1\t# Title' $'4\t## Part' '4 lines')" "$(run '@@ read bom.md outline')"

mkdir -p spaces
printf '%s\n' 'a  b' 'c' > spaces/one.txt
printf '%s\n' 'd' > spaces/two.txt
check "a find of text made of spaces is no listing" "$(printf '%s\n' '== spaces/one.txt' $'1\ta  b')" "$(run $'@@ find spaces\n  ')"
check "a find drops a line of spaces after its text" "$(printf '%s\n' '== spaces/one.txt' $'2\tc')" "$(run $'@@ find spaces/one.txt\nc\n   ')"
check "find +N with text made of spaces" "$(printf '%s\n' '== spaces/one.txt' $'1\ta  b' $'2\tc')" "$(run $'@@ find spaces/one.txt +1\n ')"
run $'@@ find spaces\n  \n@@ % *~\n  \n_' > /dev/null
check "a find and swap of text made of spaces" "$(printf '%s\n' a_b c d)" "$(cat spaces/one.txt spaces/two.txt)"

mkdir -p mixed
printf 'abc\x00def\nabc\n' > mixed/data.bin
printf 'xyz\n' > mixed/text.txt
check "a find says how many binary files it skipped" "$(printf '%s\n' 'no line holds "abc"' '1 binary file skipped')" "$(run $'@@ find mixed\nabc')"
{ head -c 8000 /dev/zero | tr '\0' a; printf '\0\nneedle\n'; } > late.txt
check "a find reads a file whose first NUL comes after 8000 bytes" "$(printf '%s\n' '== late.txt' $'2\tneedle')" "$(run $'@@ find late.txt\nneedle')"

printf 'foo  \nbar\n' > trail.txt
check "a swap whose first line misses by trailing whitespace says so" 'trail.txt: no line ends with "foo", the first of swap'"'"'s 2; line 1 holds it with other trailing whitespace' "$(run $'@@ trail.txt swap\nfoo\nbar\n@@ with\nX')"
printf 'foo\r\nbar\nbaz\n' > mixedcr.txt
check "a swap whose first line misses by a CR says so" 'mixedcr.txt: no line ends with "foo", the first of swap'"'"'s 2; line 1 holds it with a CR at its end; edit it by its number' "$(run $'@@ mixedcr.txt swap\nfoo\nbar\n@@ with\nX')"
printf 'a\nb\r\nc\n' > middlecr.txt
check "a swap whose middle line misses by a CR says so" 'middlecr.txt: swap matches 1 of its 3 lines from line 1, then line 2 ends in a CR; edit it by its number' "$(run $'@@ middlecr.txt swap\na\nb\nc\n@@ with\nX')"
check "a swap whose middle line misses a CRLF line by more than its CR" 'middlecr.txt: swap matches 1 of its 3 lines from line 1, then line 2 is "b" where it has "q"' "$(run $'@@ middlecr.txt swap\na\nq\nc\n@@ with\nX')"
printf 'a\n\r\nc\n' > blankcr.txt
check "a swap whose blank line misses by a CR says so" 'blankcr.txt: swap matches 1 of its 3 lines from line 1, then line 2 ends in a CR; edit it by its number' "$(run $'@@ blankcr.txt swap\na\n\nc\n@@ with\nX')"
printf 'a\nb\r\nc\nd\n' > gapcr.txt
check "a swap whose last line above @@ ... misses by a CR says so" 'gapcr.txt: swap matches 1 of its 2 lines from line 1, then line 2 ends in a CR; edit it by its number' "$(run $'@@ gapcr.txt swap\na\nb\n@@ ...\nd\n@@ with\nX')"
printf 'a\nb  \nc\nd\n' > gapspace.txt
check "a swap whose last line above @@ ... misses by trailing whitespace says so" 'gapspace.txt: swap matches 1 of its 2 lines from line 1, then line 2 has other trailing whitespace' "$(run $'@@ gapspace.txt swap\na\nb\n@@ ...\nd\n@@ with\nX')"
printf 'a\nbee\nc\nd\n' > gapmore.txt
check "a swap whose last line above @@ ... only starts its file line says so" 'gapmore.txt: swap matches 1 of its 2 lines from line 1, then line 2 is "bee" where it has "b"' "$(run $'@@ gapmore.txt swap\na\nb\n@@ ...\nd\n@@ with\nX')"
printf 'foo\n' > spaced.txt
check "a one-line swap quotes its trailing space" 'spaced.txt: no line holds "foo ", swap'"'"'s one line; line 1 holds it with other trailing whitespace' "$(run $'@@ spaced.txt swap\nfoo \n@@ with\nX')"
check "a one-line swap with spaces on both sides" 'spaced.txt: no line holds "foo ", swap'"'"'s one line; line 1 holds it with other whitespace around it' "$(run $'@@ spaced.txt swap\n foo \n@@ with\nX')"
printf 'a\nb\n' > noblank.txt
check "a swap whose first line is empty, where no line is" 'noblank.txt: no line is empty, the first of swap'"'"'s 2' "$(run $'@@ noblank.txt swap\n\na\n@@ with\nX')"
printf 'a\n\nb\n' > blanks.txt
check "a swap whose first line is spaces, where a blank line has none" 'blanks.txt: no line is "  ", the first of swap'"'"'s 2; line 2 is blank with other whitespace' "$(run $'@@ blanks.txt swap\n  \nb\n@@ with\nX')"
check "an unescaped @@ text line names the escape" 'block 1 line 3: no line range, and a text line that starts with @@ is written \@@' "$(run $'@@ blanks.txt swap\nb\n@@ foo')"
check "a refused header is named before a bad line under it" 'block 1 line 1: 1~ takes no guard' "$(run $'@@ blanks.txt 1~ b\n@@x')"

printf '%s\n' l1 l2 l3 l4 l5 l6 > moves.txt
run '@@ read moves.txt' > /dev/null
check "a report names no line the call removed" 'moves.txt: -3 from 6' "$(run $'@@ moves.txt 2-3 l2 ... l3\nX\n@@ 4-5 l4 ... l5' | head -1)"
printf '%s\n' l1 l2 l3 > moves.txt
run '@@ read moves.txt' > /dev/null
check "a report after 0+ and a replace of line 1 names line 2" 'moves.txt: +1 from 2' "$(run $'@@ moves.txt 0+\nT\n@@ 1 l1\nY' | head -1)"

version='"_meta":{"io.modelcontextprotocol/protocolVersion":"2026-07-28","io.modelcontextprotocol/clientCapabilities":{}}'

send '{"jsonrpc":"2.0","id":"probe","method":"server/discover","params":{'"$version"'}}'
check "discover" '["probe","complete",["2026-07-28"],{},"txt"]' "$(jq -c '[.id, .result.resultType, .result.supportedVersions, .result.capabilities.tools, .result._meta["io.modelcontextprotocol/serverInfo"].name]' <<< "$reply")"
check "discover sends instructions" "true" "$(jq -r '.result.instructions | startswith("txt reads")' <<< "$reply")"

send '{"jsonrpc":"2.0","id":2,"method":"tools/list","params":{'"$version"'}}'
check "tools/list from a request that names its version" '["tool",["spec"],"complete",3600000,"public"]' "$(jq -c '[.result.tools[0].name, .result.tools[0].inputSchema.required, .result.resultType, .result.ttlMs, .result.cacheScope]' <<< "$reply")"

send '{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"tool","arguments":{"spec":["@@ read seed.txt"],"key":"'"$key"'"},'"$version"'}}'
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
wait
check "the server exits once its input closes" 0 $?

rm -rf "$work" "$pipes"
echo "$failures failed"
[ "$failures" -eq 0 ]
