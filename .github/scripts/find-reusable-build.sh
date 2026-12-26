#!/usr/bin/env bash
#
# Decide whether a pull request can be tested against packages main already
# built, instead of compiling its own.
#
# Most of a pull request run is compiling (about 70 minutes on Windows), and a
# change that only touches the scenario suite or the documentation compiles to
# exactly what main compiled to. For such a change the build jobs are skipped
# and the integration tests run against the artifacts of a Build main run.
#
# That is only sound when nothing between the commit that run built and the
# commit under test can change a package. So the comparison is not "what does
# this pull request touch" but "what differs between the commit main built
# and this one" - which also covers a merge to main whose own build was
# cancelled or has not finished: its changes are in that diff.
#
# The rule is an allowlist (is_harmless below): a path it does not name means
# "build". Wrong in that direction costs a build; wrong in the other tests a
# stale binary and calls it green.
#
# Every failure - the API not answering, an artifact missing or expired, a
# diff too large to list - falls back to building, and exits 0.
#
# Environment:
#   GH_TOKEN      token with actions:read and contents:read
#   REPO          owner/name
#   HEAD_SHA      the commit under test (the pull request's merge commit)
#   NEEDED        the artifact names the tests download, space separated,
#                 with VERSION standing in for the version, e.g.
#                 "NSCP-VERSION-x64 NSCP-VERSION-macos-arm64"
#   WORKFLOW      workflow file whose runs are reused, default build-main.yml
#   BRANCH        branch those runs built, default main
#
# Writes to $GITHUB_OUTPUT (stdout when unset):
#   reuse=true|false
#   run-id=<run>          when reuse=true
#   version=<version>     when reuse=true: the version the artifacts carry
#   artifacts=<json list> when reuse=true: NEEDED with the version filled in
#
# Runnable by hand:
#   GH_TOKEN=... REPO=mickem/nscp HEAD_SHA=$(git rev-parse HEAD) \
#     NEEDED="NSCP-VERSION-x64" .github/scripts/find-reusable-build.sh

set -uo pipefail

WORKFLOW="${WORKFLOW:-build-main.yml}"
BRANCH="${BRANCH:-main}"
out="${GITHUB_OUTPUT:-/dev/stdout}"

build() {
  echo "Building: $1"
  echo "reuse=false" >> "$out"
  if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    echo "**Building the packages:** $1" >> "$GITHUB_STEP_SUMMARY"
  fi
  exit 0
}

# Paths that cannot change what a build produces or what its unit tests run.
#
#  tests/   the jest scenario suite and its fixtures - except the CMake file,
#           which declares C++ unit tests.
#  docs/    built by the documentation pipeline, never by the package build.
#  .claude/, CLAUDE.md, .gitignore   tooling for people and agents.
#
# Deliberately absent: .github/ (a workflow change is tested by running it),
# *_test.cpp (compiled, run by ctest), web/ and scripts/ (shipped inside the
# packages), and top-level *.md files (THIRD-PARTY-NOTICES.md is packaged).
is_harmless() {
  case "$1" in
    tests/CMakeLists.txt) return 1 ;;
    tests/*|docs/*|.claude/*|CLAUDE.md|.gitignore) return 0 ;;
    *) return 1 ;;
  esac
}

for var in GH_TOKEN REPO HEAD_SHA NEEDED; do
  [ -n "${!var:-}" ] || build "$var is not set"
done

# The newest successful run only. An older one differs from HEAD by
# everything the newer one does and more, so if the newest does not qualify
# none will.
run=$(gh api "repos/$REPO/actions/workflows/$WORKFLOW/runs?branch=$BRANCH&status=success&per_page=1" \
  --jq '.workflow_runs[0] | select(. != null) | "\(.id) \(.head_sha)"' 2>/dev/null) \
  || build "could not list the $WORKFLOW runs"
[ -n "$run" ] || build "no successful $WORKFLOW run on $BRANCH"
run_id=${run%% *}
run_sha=${run##* }

# The compare API lists at most 300 files; at that size, build.
cmp=$(gh api "repos/$REPO/compare/$run_sha...$HEAD_SHA?per_page=1" 2>/dev/null) \
  || build "could not compare $run_sha with $HEAD_SHA"
behind=$(jq -r '.behind_by' <<< "$cmp")
[ "$behind" = "0" ] || build "run $run_id built $run_sha, which is not an ancestor of $HEAD_SHA"
count=$(jq -r '.files | length' <<< "$cmp")
[ "$count" -lt 300 ] || build "more than 300 files changed since run $run_id"

# A rename counts under both names: moving a source file out of the tree
# changes the build as surely as editing it.
while IFS= read -r file; do
  [ -n "$file" ] || continue
  is_harmless "$file" || build "$file changed since run $run_id (${run_sha:0:8})"
done < <(jq -r '.files[] | .filename, (.previous_filename // empty)' <<< "$cmp")

# What the run kept, to read the version off and to check nothing expired.
have=$(gh api "repos/$REPO/actions/runs/$run_id/artifacts?per_page=100" \
  --jq '.artifacts[] | select(.expired | not) | .name' 2>/dev/null) \
  || build "could not list the artifacts of run $run_id"

# The version is whatever sits between "NSCP-" and the first needed suffix.
first=${NEEDED%% *}
suffix=${first#NSCP-VERSION}
version=""
while IFS= read -r name; do
  case "$name" in
    NSCP-*"$suffix")
      candidate=${name#NSCP-}
      candidate=${candidate%"$suffix"}
      # "-x64" also ends "-ubuntu-24.04-x64": a version has no dash-separated
      # platform in it, so take the match that is a version and nothing else.
      if [[ "$candidate" =~ ^[0-9]+\.[0-9]+\.[0-9]+([-+.][0-9A-Za-z.]+)?$ ]] \
         && grep -qxF "NSCP-$candidate$suffix" <<< "$have" \
         && { [ -z "$version" ] || [ "${#candidate}" -lt "${#version}" ]; }; then
        version=$candidate
      fi
      ;;
  esac
done <<< "$have"
[ -n "$version" ] || build "run $run_id has no artifact named like $first"

artifacts="[]"
for pattern in $NEEDED; do
  name=${pattern/VERSION/$version}
  grep -qxF "$name" <<< "$have" || build "run $run_id has no artifact $name (expired, or not built on $BRANCH)"
  artifacts=$(jq -c --arg n "$name" '. + [$n]' <<< "$artifacts")
done

echo "Reusing the packages of run $run_id (${run_sha:0:8}, version $version): nothing that is compiled or packaged changed since."
{
  echo "reuse=true"
  echo "run-id=$run_id"
  echo "version=$version"
  echo "artifacts=$artifacts"
} >> "$out"
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
  {
    echo "**Reusing the packages of [run $run_id](https://github.com/$REPO/actions/runs/$run_id)**"
    echo "(commit \`${run_sha:0:8}\`, version \`$version\`): nothing that is compiled or packaged"
    echo "changed between that commit and this one, so the build jobs are skipped and the"
    echo "integration tests run against main's artifacts."
  } >> "$GITHUB_STEP_SUMMARY"
fi
