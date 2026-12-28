#!/usr/bin/env bash
set -euo pipefail

if [[ $# != 1 ]]; then
  echo "Usage: bash tools/coverage.sh <base-commit>" >&2
  exit 2
fi

cd "$(git rev-parse --show-toplevel)"
base=$(git rev-parse --verify --end-of-options "${1}^{commit}")
git merge-base "$base" HEAD >/dev/null

work_dir=$(mktemp -d)
trap 'rm -f -- "$work_dir"/*.profraw "$work_dir/coverage.profdata" "$work_dir/coverage.info"; rmdir -- "$work_dir"' EXIT

coverage=(-c pluteus.coverage=true)
tests=(//core:media_test //core/tests:repository_test //capi:c_api_test //capi:c_api_shared_test //cli:output_test)
objects=("${tests[@]}" //cli:pluteus '//capi:pluteus_c[shared]')

# The CLI runs in subprocesses and the shared ABI test loads the library.
object_paths=$(buck2 build "${coverage[@]}" "${objects[@]}" --show-full-simple-output)
buck2 test "${coverage[@]}" "${tests[@]}" -- --env "LLVM_PROFILE_FILE=$work_dir/%p-%m.profraw" >&2
llvm-profdata merge -sparse "$work_dir"/*.profraw -o "$work_dir/coverage.profdata"

cov_args=(-instr-profile="$work_dir/coverage.profdata")
while IFS= read -r object; do
  cov_args+=(-object "$object")
done <<< "$object_paths"

# Limit the denominator to tracked production sources in the tested layers.
mapfile -d '' -t sources < <(git ls-files -z -- core/src core/include capi/src capi/include cli/main.cpp)
llvm-cov export -format=lcov "${cov_args[@]}" -sources "${sources[@]}" > "$work_dir/coverage.info"
if ! grep -q '^DA:' "$work_dir/coverage.info"; then
  echo 'No line coverage was collected for the native sources.' >&2
  exit 1
fi

printf '## Overall native coverage\n\n```text\n'
llvm-cov report "${cov_args[@]}" -sources "${sources[@]}"
printf '```\n\n## Changed-line coverage\n\n```text\n'

# Use the PR merge base and compare commits, not any local edits.
diff-cover "$work_dir/coverage.info" --compare-branch "$base" \
  --ignore-staged --ignore-unstaged
printf '```\n'
