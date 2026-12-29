#!/usr/bin/env bash
# Tests and builds the web app, commits the result to the `pages` branch and pushes it.
set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"
export PATH="$HOME/.bun/bin:$PATH"
BRANCH="${PAGES_BRANCH:-pages}"
REMOTE="${PAGES_REMOTE:-origin}"
PUSH=1

case "${1:-}" in
  "") ;;
  --no-push) PUSH=0 ;;
  *) echo "Usage: $0 [--no-push]"; exit 2 ;;
esac

REVISION="$(git rev-parse --short HEAD)"
git diff --quiet HEAD -- . || REVISION="$REVISION, with uncommitted changes"

bun install --frozen-lockfile
bun test
bun run build

WORKTREE="$(mktemp -d "${TMPDIR:-/tmp}/joulemeter-pages.XXXXXX")"
cleanup() {
  git worktree remove --force "$WORKTREE" 2>/dev/null || rm -rf "$WORKTREE"
}
trap cleanup EXIT

if git show-ref --verify --quiet "refs/heads/$BRANCH"; then
  git worktree add "$WORKTREE" "$BRANCH"
elif git ls-remote --exit-code --heads "$REMOTE" "$BRANCH" >/dev/null 2>&1; then
  git fetch "$REMOTE" "$BRANCH:$BRANCH"
  git worktree add "$WORKTREE" "$BRANCH"
else
  git worktree add --orphan -b "$BRANCH" "$WORKTREE"
fi

git -C "$WORKTREE" rm -rfq --ignore-unmatch .
cp -a dist/. "$WORKTREE"
touch "$WORKTREE/.nojekyll"
git -C "$WORKTREE" add -A
if git -C "$WORKTREE" diff --cached --quiet; then
  echo "Nothing changed on '$BRANCH'."
else
  git -C "$WORKTREE" commit -qm "Deploy web app ($REVISION)"
fi

if [[ "$PUSH" -eq 1 ]]; then
  git push -u "$REMOTE" "$BRANCH"
fi
