#!/bin/bash
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  SessionStart hook for Claude Code: the commits that Claude makes in the session are
#  checked by QA/git-hooks/commit-msg.  The option of git is set in the environment of
#  Claude's commands only: no configuration file is changed, nor are other commits checked.
[ -n "${CLAUDE_ENV_FILE:-}" ] || exit 0
n=${GIT_CONFIG_COUNT:-0}
{
  echo "export GIT_CONFIG_KEY_$n=core.hooksPath"
  printf 'export GIT_CONFIG_VALUE_%s=%q\n' "$n" "$CLAUDE_PROJECT_DIR/QA/git-hooks"
  echo "export GIT_CONFIG_COUNT=$((n + 1))"
} >> "$CLAUDE_ENV_FILE"
