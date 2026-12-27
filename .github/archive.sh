#!/usr/bin/env bash
# Add the files in results/ to the permanent archive, the "results" branch.
# Used by the workflows on main:  bash .github/archive.sh NAME
set -euo pipefail
name=$1
short=${GITHUB_SHA:0:7}
id="$(date -u +%F)_${short}_run${GITHUB_RUN_ID}-${GITHUB_RUN_ATTEMPT}"
url="$GITHUB_SERVER_URL/$GITHUB_REPOSITORY"
test -n "$(ls -A results)"

git config user.name "github-actions[bot]"
git config user.email "41898282+github-actions[bot]@users.noreply.github.com"

for wait in 5 10 20 40 0; do
  tree=$(mktemp -d)/tree
  found=0
  git ls-remote --exit-code --heads origin refs/heads/results > /dev/null || found=$?
  if [ "$found" = 0 ]; then
    git fetch --quiet --depth 1 origin refs/heads/results
    git worktree add --quiet --detach "$tree" FETCH_HEAD
  elif [ "$found" = 2 ]; then  # first use: a branch without history
    git worktree add --quiet --detach "$tree"
    git -C "$tree" checkout --quiet --orphan "archive-$RANDOM"
    git -C "$tree" rm -rfq .
    cat > "$tree/README.md" <<'EOF'
# Archived results

Results produced on the main branch, added automatically once all checks of their workflow pass. Earlier entries are never edited or replaced. **All results are simulated data.**

Each folder holds the result files, `run.json` (commit and run that made them) and `SHA256SUMS`. To check one, run `sha256sum -c SHA256SUMS` inside it.

| Date | Campaign | Commit | Run | Files |
|---|---|---|---|---|
EOF
  else
    echo "cannot reach the repository" >&2
    exit 1
  fi

  dir="$tree/$name/$id"
  mkdir -p "$dir"
  cp -R results/. "$dir/"
  printf '{\n  "campaign": "%s",\n  "date": "%s",\n  "commit": "%s",\n  "run": "%s"\n}\n' \
    "$name" "$(date -u +%FT%TZ)" "$GITHUB_SHA" "$url/actions/runs/$GITHUB_RUN_ID" > "$dir/run.json"
  (cd "$dir" && find . -type f ! -name SHA256SUMS -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS)
  echo "| $(date -u +%F) | $name | [$short]($url/commit/$GITHUB_SHA) | [$GITHUB_RUN_ID]($url/actions/runs/$GITHUB_RUN_ID) | [open]($name/$id) |" >> "$tree/README.md"

  git -C "$tree" add -A -f
  git -C "$tree" commit --quiet -m "Archive $name results of $short"
  if git -C "$tree" push --quiet origin HEAD:refs/heads/results; then
    echo "archived: $url/tree/results/$name/$id"
    exit 0
  fi
  sleep "$wait"  # another workflow archived at the same moment: start again from its version
done
echo "the results could not be archived" >&2
exit 1
