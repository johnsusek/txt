#!/bin/bash
# Writes the mutants that survived every Mull SQLite report given as markdown, grouped by file, with the line each one changes.
# Mull's cache keeps only failed runs as kills, so a mutant one suite killed by timing out shows as surviving in a later report. Only mutants
# every build holds count, since the sanitized fuzz builds hold some calls the plain build doesn't.
set -eu
root="$(pwd)/"
attach=""
rows=""
index=0

for report in "$@"; do
  index=$((index + 1))
  name="report$index"
  attach+="attach '$report' as $name; "
  rows+="${rows:+ union all }select mutant_id, execution_status, filename, line_number, column_number, mutator, mutation_replacement from $name.mutant"
done

query() { sqlite3 -separator $'\t' :memory: "$attach create temp view every as $rows; $1"; }

shared="from every group by mutant_id having count(*) = $#"
survivors="select filename, line_number, column_number, mutator, mutation_replacement $shared and max(execution_status != 2) = 0"
echo "# Surviving mutants"
echo
echo "$(query "select count(*) from ($survivors)") of $(query "select count(*) from (select mutant_id $shared)") mutants survived tests/test.sh and the fuzz corpora."
file=""

while IFS=$'\t' read -r path line column mutator replacement; do
  if [ "$path" != "$file" ]; then
    file="$path"
    printf '\n## %s\n\n' "${path#"$root"}"
  fi

  source="$(sed -n "${line}p" "$path")"
  source="${source#"${source%%[![:space:]]*}"}"
  replacement="${replacement//&lt;/<}"
  replacement="${replacement//&gt;/>}"
  replacement="${replacement//&quot;/\"}"
  replacement="${replacement//&amp;/&}"
  printf -- '- %s:%s `%s` to `%s`: `%s`\n' "$line" "$column" "$mutator" "${replacement:-(removed)}" "$source"
done < <(query "$survivors order by filename, line_number, column_number")
