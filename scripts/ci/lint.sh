#!/bin/sh
# ---------------------------------------------------------------------------
# lint.sh —— 仓库离线 lint 入口（hosted CI 与本地同名入口一致）
#
# 覆盖两类静态检查：
#   1. ruff（E9,F63,F7,F82）：Python 工具脚本的语法错误与未定义名等硬错误；
#   2. sh -n：仓库内所有 shell 脚本的语法检查。
#
# 退出码：0 = 全部通过；非 0 = 存在 lint 失败。
# 用法：sh scripts/ci/lint.sh
# ---------------------------------------------------------------------------
set -eu

REPO_ROOT=$(git rev-parse --show-toplevel)
cd "$REPO_ROOT"

# 选择 Python 解释器：python3 优先，回退 python；两者都要能真正启动。
detect_py() {
  for cand in python3 python; do
    if command -v "$cand" >/dev/null 2>&1 && "$cand" -c 'import sys' >/dev/null 2>&1; then
      echo "$cand"
      return 0
    fi
  done
  return 1
}
PY=$(detect_py) || { echo "lint: 找不到可用的 python3 / python" >&2; exit 1; }

echo "== ruff check（E9,F63,F7,F82）=="
PY_FILES=$(git ls-files '*.py')
if [ -n "$PY_FILES" ]; then
  # shellcheck disable=SC2086
  "$PY" -m ruff check --select E9,F63,F7,F82 $PY_FILES
else
  echo "  - 未跟踪到 Python 文件，跳过"
fi

echo "== shell 脚本语法检查（sh -n）=="
SH_FILES=$(git ls-files '*.sh')
if [ -n "$SH_FILES" ]; then
  for f in $SH_FILES; do
    sh -n "$f"
    echo "  ok: $f"
  done
else
  echo "  - 未跟踪到 shell 脚本，跳过"
fi

echo "lint: 全部通过"
