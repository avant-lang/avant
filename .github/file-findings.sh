#!/bin/bash
# The scheduled tier's findings as issues: each DIR/NAME.md (its first line
# the title, the rest the body, as tools/scheduled.sh writes them) becomes
# an issue unless one of that title exists already, open or closed (a
# finding closed with its reason is not filed again), with the run's link
# and, for an input of at most 4 KiB beside it (NAME.input), the input in
# base64 (the job's artifact keeps every input).
#
#   bash .github/file-findings.sh DIR
#
# Needs GH_TOKEN (the job's token, with issues: write) and gh; without a
# token (a rehearsal, a fork) it prints each issue it would file and files
# none. Status 0 unless gh fails.
set -euo pipefail
[ $# -eq 1 ] || { echo "usage: bash .github/file-findings.sh DIR" >&2; exit 2; }
dir=$1
run="${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:-}/actions/runs/${GITHUB_RUN_ID:-}"
n=0; filed=0
for f in "$dir"/*.md; do
  [ -e "$f" ] || continue
  n=$((n + 1))
  title=$(head -n 1 "$f" | cut -c1-200)
  body=$(mktemp)
  { tail -n +2 "$f"; echo; echo "The run: $run"
    in=${f%.md}.input
    if [ -f "$in" ] && [ "$(wc -c < "$in")" -le 4096 ]; then echo; echo "The input, in base64 ($(wc -c < "$in") bytes):"; echo; echo '```'; base64 "$in"; echo '```'; fi; } > "$body"
  if [ -z "${GH_TOKEN:-}" ]; then
    echo "would file: $title"
  elif [ -n "$(gh issue list --state all --search "in:title \"$title\"" --json title --jq ".[] | select(.title == \"${title//\"/\\\"}\") | .title" 2> /dev/null)" ]; then
    echo "already filed: $title"
  else
    gh issue create --title "$title" --body-file "$body" --label scheduled-finding 2> /dev/null \
      || gh issue create --title "$title" --body-file "$body"
    filed=$((filed + 1))
  fi
  rm -f "$body"
done
echo "findings: $n, filed now: $filed"
