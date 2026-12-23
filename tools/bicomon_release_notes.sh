#!/bin/bash
# Usage: bicomon_release_notes.sh v2.15.4-bicomon.0.1
set -euo pipefail

TAG="$1"
UPSTREAM="${UPSTREAM:-https://github.com/bitaxeorg/ESP-Miner}"
REPO="${GITHUB_SERVER_URL:-https://github.com}/${GITHUB_REPOSITORY:-Killdos26/ESP-Miner-Bicomon}"

fail() { echo "::error::$1" >&2; exit 1; }

[[ "$TAG" =~ ^(v[0-9]+\.[0-9]+\.[0-9]+[a-z0-9]*)-bicomon\.([0-9]+(\.[0-9]+)?)$ ]] || fail "Tag $TAG must look like v2.15.4-bicomon.0.1"
BASE="${BASH_REMATCH[1]}"
VERSION="${BASH_REMATCH[2]}"

git fetch -q --no-tags "$UPSTREAM" "refs/tags/$BASE:refs/upstream-tags/$BASE" || fail "Official release $BASE not found"
git merge-base --is-ancestor "refs/upstream-tags/$BASE" "$TAG" || fail "$TAG is not based on official release $BASE"

PREVIOUS="$(git tag -l 'v*-bicomon.*' --sort=-v:refname | awk -v tag="$TAG" 'found { print; exit } $0 == tag { found = 1 }')"
RANGE="${PREVIOUS:-refs/upstream-tags/$BASE}...$TAG"

if [[ "$VERSION" == 0.* ]]; then
    echo "Early test version."
    echo
fi
echo "## Changes"
echo
CHANGES="$(git log --no-merges --cherry-pick --right-only --reverse --format='- %s (%h)' "$RANGE" "^refs/upstream-tags/$BASE")"
echo "${CHANGES:-- No code changes}"
echo
echo "## Official firmware"
echo
echo "Unofficial build based on ESP-Miner $BASE:"
echo "$UPSTREAM/releases/tag/$BASE"
if [ -n "$PREVIOUS" ]; then
    echo
    echo "All changes since $PREVIOUS:"
    echo "$REPO/compare/$PREVIOUS...$TAG"
fi
echo
echo "## Install"
echo
echo "Upload esp-miner.bin on the Update page of AxeOS. Settings are kept."
