#!/bin/bash
# Runs appversion.sh in a throwaway repo through the states a build meets and asserts the stamp.
# APPVERSION=<file> tests another copy (the pre-fix script is the negative control).
set -u
here=$(cd "$(dirname "$0")" && pwd -P)
APPVERSION=${APPVERSION:-$here/appversion.sh}
tmp=$(mktemp -d)
[ -n "$tmp" ] && [ -d "$tmp" ] || { echo "no temp dir"; exit 2; }
trap 'rm -rf "$tmp"' EXIT
fails=0

g() { git -c user.name=t -c user.email=t@example.invalid -c commit.gpgsign=false "$@"; }

repo=$tmp/repo
mkdir -p "$repo/rehlds/version"
cp "$here/version.h" "$repo/rehlds/version/version.h"
cp "$APPVERSION" "$repo/rehlds/version/appversion.sh"
# Generated and gitignored in the real tree; tracked here, every run would read as +m.
echo "rehlds/version/appversion.h" >"$repo/.gitignore"
git init -q "$repo"
g -C "$repo" add -A
g -C "$repo" commit -q -m one
for n in two three; do echo "$n" >"$repo/f.txt"; g -C "$repo" add f.txt; g -C "$repo" commit -q -m "$n"; done

header=$repo/rehlds/version/appversion.h
base=$(sed -n 's/.*VERSION_MAJOR[^0-9]*\([0-9]\+\).*/\1/p' "$here/version.h" | head -1).$(sed -n 's/.*VERSION_MINOR[^0-9]*\([0-9]\+\).*/\1/p' "$here/version.h" | head -1).$(sed -n 's/.*VERSION_MAINTENANCE[^0-9]*\([0-9]\+\).*/\1/p' "$here/version.h" | head -1)

stamp() { # stamp <dir>: run the script there, print "<APP_VERSION> <APP_COMMIT_SHA>"
  bash "$1/rehlds/version/appversion.sh" "$1" >"$tmp/out" 2>&1 || return 1
  tr -d '\r"' <"$1/rehlds/version/appversion.h" | awk '/#define APP_VERSION /{v=$3} /#define APP_COMMIT_SHA /{s=$3} END{print v, s}'
}

check() { # check <name> <want> <got>
  if [ "$2" = "$3" ]; then echo "ok   $1 ($3)"; else echo "FAIL $1 (want '$2', got '$3')"; sed 's/^/     /' "$tmp/out"; fails=$((fails + 1)); fi
}

head7() { git -C "$repo" rev-parse --short=7 HEAD; }

check "clean" "$base.3-dev $(head7)" "$(stamp "$repo")"

echo staged >"$repo/f.txt"; g -C "$repo" add f.txt
check "staged edit" "$base.3-dev+m $(head7)" "$(stamp "$repo")"
g -C "$repo" reset -q --hard

echo new >"$repo/untracked.txt"
check "untracked file" "$base.3-dev+m $(head7)" "$(stamp "$repo")"
rm "$repo/untracked.txt"

check "clean again" "$base.3-dev $(head7)" "$(stamp "$repo")"

g -C "$repo" commit -q --amend -m "three, amended"
check "amended commit, same count" "$base.3-dev $(head7)" "$(stamp "$repo")"

g -C "$repo" checkout -q -b sibling HEAD~1
echo sibling >"$repo/f.txt"; g -C "$repo" commit -q -am "sibling three"
check "sibling branch at the same depth" "$base.3-dev $(head7)" "$(stamp "$repo")"

shallow=$tmp/shallow
git clone -q --depth=1 "file://$repo" "$shallow"
rm -f "$shallow/rehlds/version/appversion.h"
if stamp "$shallow" >/dev/null || [ -f "$shallow/rehlds/version/appversion.h" ]; then
  check "shallow clone refuses" "refused" "stamped"
else
  check "shallow clone refuses" "refused" "refused"
fi

got=$(REHLDS_ALLOW_NO_GIT=1 stamp "$shallow")
check "shallow clone with REHLDS_ALLOW_NO_GIT" "$base.0-nogit nogit" "$got"

if [ "$fails" -ne 0 ]; then echo "$fails appversion case(s) failed"; exit 1; fi
echo "all appversion cases passed"
