#!/bin/bash
# The scheduled tier's findings as rolling digest issues: all DIR/NAME.md files
# sharing a campaign prefix (`<campaign>: ...`) are grouped into ONE open issue
# titled `scheduled: <campaign> findings` (label `scheduled-finding`). If an
# open digest issue for that campaign already exists, the new run's summary is
# appended as a comment instead of opening another issue. This caps scheduled
# reporting to at most one open issue per campaign while keeping every finding's
# summary and artifact link visible.
#
#   bash .github/file-findings.sh DIR
#
# Needs GH_TOKEN (the job's token, with issues: write) and gh; without a
# token (a rehearsal, a fork) it prints each digest it would file or comment on
# and modifies nothing. Status 0 unless gh fails.
set -euo pipefail
[ $# -eq 1 ] || { echo "usage: bash .github/file-findings.sh DIR" >&2; exit 2; }
dir=$1
run="${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:-}/actions/runs/${GITHUB_RUN_ID:-}"
sha="${GITHUB_SHA:-unknown}"
max_list="${CI_FINDINGS_MAX_LIST:-25}"
max_full="${CI_FINDINGS_MAX_FULL:-5}"

shopt -s nullglob
files=("$dir"/*.md)
shopt -u nullglob

if [ "${#files[@]}" -eq 0 ]; then
  echo "findings: 0, filed now: 0"
  exit 0
fi

# Group finding files by campaign prefix (text before first ':', lowercased).
declare -A groups=()
campaigns=()
for f in "${files[@]}"; do
  title=$(head -n 1 "$f" | cut -c1-200)
  if [[ "$title" == *:* ]]; then
    camp="${title%%:*}"
  else
    camp="general"
  fi
  camp=$(printf '%s' "$camp" | tr '[:upper:]' '[:lower:]' | tr -cd 'a-z0-9_-')
  [ -n "$camp" ] || camp="general"
  if [ -z "${groups[$camp]+x}" ]; then
    campaigns+=("$camp")
    groups[$camp]="$f"
  else
    groups[$camp]+=$'\n'"$f"
  fi
done

filed=0
commented=0
for camp in "${campaigns[@]}"; do
  mapfile -t cfiles <<< "${groups[$camp]}"
  count=${#cfiles[@]}
  digest_title="scheduled: ${camp} findings"
  body=$(mktemp)
  {
    echo "Scheduled campaign \`${camp}\` reported **${count}** finding(s) at commit \`${sha:0:12}\`."
    echo
    echo "Run: ${run}"
    echo
    if [ "$count" -le "$max_full" ]; then
      for f in "${cfiles[@]}"; do
        ftitle=$(head -n 1 "$f" | cut -c1-200)
        echo "### ${ftitle}"
        echo
        tail -n +2 "$f"
        in="${f%.md}.input"
        if [ -f "$in" ] && [ "$(wc -c < "$in")" -le 4096 ]; then
          echo
          echo "Input in base64 ($(wc -c < "$in") bytes):"
          echo '```'
          base64 "$in"
          echo '```'
        fi
        echo
      done
    else
      echo "Showing first ${max_list} of ${count} findings (full details and inputs are in the job artifact):"
      echo
      shown=0
      for f in "${cfiles[@]}"; do
        if [ "$shown" -ge "$max_list" ]; then
          break
        fi
        ftitle=$(head -n 1 "$f" | cut -c1-200)
        echo "- ${ftitle}"
        shown=$((shown + 1))
      done
      if [ "$count" -gt "$max_list" ]; then
        echo "- ... and $((count - max_list)) more in the job artifact"
      fi
    fi
  } > "$body"

  if [ -z "${GH_TOKEN:-}" ]; then
    echo "would report (${count} findings): ${digest_title}"
  else
    existing=$(gh issue list --state open --search "in:title \"${digest_title}\"" --json number,title \
      --jq ".[] | select(.title == \"${digest_title}\") | .number" 2>/dev/null | head -n 1 || true)
    if [ -n "$existing" ]; then
      gh issue comment "$existing" --body-file "$body"
      commented=$((commented + 1))
    else
      gh issue create --title "$digest_title" --body-file "$body" --label scheduled-finding 2>/dev/null \
        || gh issue create --title "$digest_title" --body-file "$body"
      filed=$((filed + 1))
    fi
  fi
  rm -f "$body"
done

echo "findings: ${#files[@]}, digests created: ${filed}, digests updated: ${commented}"
