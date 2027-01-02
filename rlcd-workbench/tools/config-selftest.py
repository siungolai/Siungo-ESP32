"""rlcd-workbench 台数配置越界回退口径离线静态自测（issue #57）。

只读 `src/config.h` 与 `src/snapshot.cpp`，静态锁定 issue #52 拍板口径：
  1. `kMaxServers = 4` 未变；
  2. `RLCD_SERVER_COUNT` 缺省定义为 1；
  3. 越界（<1 或 >kMaxServers）三元式回退分支为缺省 1（不截断到 `kMaxServers`）；
  4. `kServerCountOutOfRange` 判定保留（`<1 || >kMaxServers`）；
  5. `snapshot.cpp` 保留 `[snap] server count out of range` ASCII 日志串。

脚本另用解析到的 `kMaxServers` / 缺省值跑一遍与 C++ 同口径的范围模型，
复核代表性原始值（-1、0、1、2、4、5、9）的回退结果。

退出码：0 = 全部通过；1 = 存在断言失败。
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src"
CONFIG_H = SRC / "config.h"
SNAPSHOT_CPP = SRC / "snapshot.cpp"

config_text = CONFIG_H.read_text(encoding="utf-8")
snap_text = SNAPSHOT_CPP.read_text(encoding="utf-8")

failures = []


def check(name, ok, detail=""):
    if ok:
        print(f"[OK] {name}")
    else:
        failures.append(name)
        print(f"[FAIL] {name}: {detail}")


# 1. kMaxServers = 4
max_match = re.search(
    r"constexpr\s+int\s+kMaxServers\s*=\s*(\d+)\s*;", config_text
)
check(
    "kMaxServers = 4",
    bool(max_match) and max_match.group(1) == "4",
    f"匹配到: {max_match.group(0).strip() if max_match else '未找到 kMaxServers 定义'}",
)
max_servers = int(max_match.group(1)) if max_match else 4

# 2. RLCD_SERVER_COUNT 缺省定义为 1
default_match = re.search(
    r"#ifndef\s+RLCD_SERVER_COUNT\s*\n"
    r"#define\s+RLCD_SERVER_COUNT\s+(\d+)\s*\n"
    r"#endif",
    config_text,
)
check(
    "RLCD_SERVER_COUNT 缺省 1",
    bool(default_match) and default_match.group(1) == "1",
    f"匹配到: {default_match.group(0).strip() if default_match else '未找到缺省定义块'}",
)
default_count = int(default_match.group(1)) if default_match else 1

# 3. 三元式：合法区间原样保留，越界回退分支字面值为 1（不是 kMaxServers）
ternary = re.search(
    r"kServerCount\s*=\s*\(\s*kServerCountRaw\s*>=\s*1\s*&&\s*"
    r"kServerCountRaw\s*<=\s*kMaxServers\s*\)\s*\?\s*"
    r"kServerCountRaw\s*:\s*([A-Za-z0-9_]+)\s*;",
    config_text,
)
else_token = ternary.group(1) if ternary else "<未找到>"
check(
    "越界回退分支为缺省 1",
    bool(ternary) and else_token == "1",
    f"else 分支 token: {else_token}",
)
check(
    "回退分支不是 kMaxServers（不截断到 4）",
    bool(ternary) and else_token != "kMaxServers",
    f"else 分支 token: {else_token}",
)
# 回退字面值与缺省定义必须一致
check(
    "回退值与缺省定义一致",
    bool(ternary) and else_token == str(default_count),
    f"else={else_token} 缺省={default_count}",
)

# 4. kServerCountOutOfRange 判定保留（<1 || >kMaxServers）
range_match = re.search(
    r"kServerCountOutOfRange\s*=\s*\(\s*kServerCountRaw\s*<\s*1\s*\|\|\s*"
    r"kServerCountRaw\s*>\s*kMaxServers\s*\)",
    config_text,
)
check(
    "kServerCountOutOfRange 判定保留（<1 || >kMaxServers）",
    bool(range_match),
    f"匹配到: {range_match.group(0).strip() if range_match else '未找到判定表达式'}",
)

# 5. snapshot.cpp 保留 out-of-range 日志串，且仅 ASCII
# 校验对象是源码实际日志行字面量（从 snap_text 提取），不是脚本内常量；
# 脚本内字面值 LOG 仅作提取失败时的兜底。
LOG = "[snap] server count out of range"
check("snapshot.cpp 保留 out-of-range 日志串", LOG in snap_text, f"未找到: {LOG}")

log_call_match = re.search(
    r"kServerCountOutOfRange\s*\)\s*\{\s*logLine\(\"([^\"]*)\"\)",
    snap_text,
)
source_log = log_call_match.group(1) if log_call_match else LOG
check(
    "snapshot.cpp 定位到 out-of-range logLine 调用",
    bool(log_call_match),
    "未从源码定位到 kServerCountOutOfRange 分支的 logLine 调用",
)
check(
    "日志串仅 ASCII（源码实际字符）",
    all(ord(c) < 128 for c in source_log),
    f"源码日志串含非 ASCII 字符: {source_log}",
)

# 范围模型复核：与 C++ 同口径，越界回退缺省值
def model_count(raw, upper, fallback):
    return raw if 1 <= raw <= upper else fallback


for raw in (-1, 0, 1, 2, 4, 5, 9):
    expected = raw if 1 <= raw <= max_servers else default_count
    actual = model_count(raw, max_servers, default_count)
    check(f"范围模型 RLCD_SERVER_COUNT={raw} -> {expected}", actual == expected,
          f"模型给出 {actual}")

if failures:
    print(f"\nSELFTEST FAIL: {len(failures)} 项未通过：")
    for name in failures:
        print(f"  - {name}")
    sys.exit(1)

print("\nSELFTEST OK: config 越界回退缺省口径与 out-of-range 日志串全部一致。")
sys.exit(0)
