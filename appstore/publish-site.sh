#!/bin/sh
# Publish docs/ to the public site repo (leok7v/talking.frog), which serves
# GitHub Pages at https://leok7v.github.io/talking.frog/. This repo's docs/ is
# the source of truth; talking.frog holds only the built site (no app source)
# and carries its own Pages workflow. Run after editing docs/.
set -e
cd "$(dirname "$0")/.."
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
git clone -q https://github.com/leok7v/talking.frog.git "$TMP"
rm -rf "$TMP/docs"; mkdir -p "$TMP/docs"
cp docs/* "$TMP/docs/"
cd "$TMP"
git add -A
if git diff --cached --quiet; then
    echo "site already up to date"
else
    git commit -q -m "update site $(date -u +%Y-%m-%dT%H:%MZ)"
    git push -q origin main
    echo "published -> https://leok7v.github.io/talking.frog/ (Pages rebuilding)"
fi
