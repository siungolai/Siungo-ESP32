#!/bin/sh
# ---------------------------------------------------------------------------
# test.sh —— 仓库离线自测入口（hosted CI 与本地同名入口一致）
#
# 收拢在基线已验证可离线通过的自测：
#   - status-oled3/tools/button-selftest.py
#   - status-oled3/tools/check-row-overlap-selftest.py
#   - status-oled3/tools/jsonfield-selftest.py
#   - status-oled3/tools/screen-mux-frame-selftest.py
#   - status-oled3/tools/status-check-size-selftest.py
#   - pet-oled3/tools/screen-mux-frame-selftest.py
#   - status-oled/tools/check_layout.py
#   - status-oled/tools/test-hooks.sh（sh 运行，18 个用例）
#   - clock-oled/tools/check-font-coverage.py
#   - loop-yield-probe/tools/analyze-selftest.py
#   - rlcd-workbench/tools/config-selftest.py
#   - rlcd-workbench/tools/panel2-band-selftest.py
#
# 退出码：0 = 全部通过；非 0 = 存在失败用例。
# 用法：sh scripts/ci/test.sh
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
PY=$(detect_py) || { echo "test: 找不到可用的 python3 / python" >&2; exit 1; }

# 部分既有自测脚本内部调用 `python`；runner 若只提供 python3，
# 在临时 PATH 放一个转发到 python3 的 `python` shim，不改既有脚本。
if ! command -v python >/dev/null 2>&1 && [ "$PY" = "python3" ]; then
  BIN_DIR=$(mktemp -d)
  cat > "$BIN_DIR/python" <<'EOF'
#!/bin/sh
exec python3 "$@"
EOF
  chmod +x "$BIN_DIR/python"
  PATH="$BIN_DIR:$PATH"
  export PATH
fi

run_py() {
  echo "== $1 =="
  "$PY" "$1"
}

run_py status-oled3/tools/button-selftest.py
run_py status-oled3/tools/check-row-overlap-selftest.py
run_py status-oled3/tools/jsonfield-selftest.py
run_py status-oled3/tools/screen-mux-frame-selftest.py
run_py status-oled3/tools/status-check-size-selftest.py
run_py pet-oled3/tools/screen-mux-frame-selftest.py
run_py status-oled/tools/check_layout.py
run_py clock-oled/tools/check-font-coverage.py
run_py loop-yield-probe/tools/analyze-selftest.py
run_py rlcd-workbench/tools/config-selftest.py
run_py rlcd-workbench/tools/panel2-band-selftest.py

echo "== status-oled/tools/test-hooks.sh =="
sh status-oled/tools/test-hooks.sh

echo "test: 全部通过"
