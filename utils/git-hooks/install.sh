#!/usr/bin/env bash
# Install repository git hooks into the local clone without changing
# core.hooksPath (so clone-local hooks such as pre-push remain active).
set -euo pipefail

root=$(git rev-parse --show-toplevel)
hooks_dir=$(git rev-parse --git-path hooks)
mkdir -p "$hooks_dir"

install -m 0755 "$root/utils/git-hooks/pre-commit" "$hooks_dir/pre-commit"
echo "installed pre-commit hook at $hooks_dir/pre-commit"
if custom_path=$(git config --get core.hooksPath 2>/dev/null) && [ -n "$custom_path" ]; then
  echo "warning: core.hooksPath is set to '$custom_path'; ensure that directory holds or delegates to pre-commit" >&2
fi
