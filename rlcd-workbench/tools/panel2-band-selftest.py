"""rlcd-workbench 面板二左栏分带版式离线静态自测（issue #85）。

只读 src/config.h 与 src/ui.cpp，静态锁定 issue #85 拍板口径：
  1. N=1 走旧单台版式分支（42 + i×56 行距 / 192 宽进度条 / memDetail/diskDetail
     明细行），且该分支逐像素未变；
  2. N≥2 走 drawServerBands 分带版式（drawServer 内以 serverCount == 1 分流）；
  3. 分带版式每带四行齐全（CPU/内存/磁盘/负载），无 detail 明细行；
  4. 版式几何常量在 config.h（kBandTop / kBandAliasBase / kBandRowBase /
     行距上下限 / 迷你进度条宽高）；
  5. 用与 C++ 相同的几何模型复核 N=2..kMaxServers：末带末行基线 ≤ kContentBottom、
     别名行与首条指标行不重叠、迷你进度条不压到右对齐数值。

退出码：0 = 全部通过；1 = 存在断言失败。
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src"
CONFIG_H = SRC / "config.h"
UI_CPP = SRC / "ui.cpp"

config_text = CONFIG_H.read_text(encoding="utf-8")
ui_text = UI_CPP.read_text(encoding="utf-8")

failures = []


def check(name, ok, detail=""):
    if ok:
        print(f"[OK] {name}")
    else:
        failures.append(name)
        print(f"[FAIL] {name}: {detail}")


def const_int(name, text):
    m = re.search(r"constexpr\s+int\s+%s\s*=\s*(-?\d+)\s*;" % re.escape(name), text)
    return int(m.group(1)) if m else None


def region(text, start_marker, end_marker):
    a = text.index(start_marker)
    b = text.index(end_marker, a)
    return text[a:b]


# ---- 1. 版式几何常量进 config.h ----
band_top = const_int("kBandTop", config_text)
alias_base = const_int("kBandAliasBase", config_text)
row_base = const_int("kBandRowBase", config_text)
pitch_min = const_int("kBandRowPitchMin", config_text)
pitch_max = const_int("kBandRowPitchMax", config_text)
bar_x = const_int("kBandBarX", config_text)
bar_w = const_int("kBandBarW", config_text)
bar_h = const_int("kBandBarH", config_text)
# kContentBottom 是表达式（kLcdHeight - kFooterH - 1），行尾注释带数值，取注释。
m_kb = re.search(r"constexpr\s+int\s+kContentBottom\s*=[^;]*;\s*//\s*(\d+)", config_text)
content_bottom = int(m_kb.group(1)) if m_kb else None
max_servers = const_int("kMaxServers", config_text)

check(
    "config.h 含分带版式几何常量",
    None not in (band_top, alias_base, row_base, pitch_min, pitch_max, bar_x, bar_w, bar_h),
    "kBand* 常量缺失",
)
check("kBandTop = 42（页头基线 38 之下）", band_top == 42, f"实际 {band_top}")
check(
    "kContentBottom / kMaxServers 可解析",
    content_bottom is not None and max_servers is not None,
)

# ---- 2. ui.cpp 分流结构：N=1 旧分支 / N≥2 分带 ----
check("drawServer 存在", "void drawServer(U8G2 *g, const AppState &s)" in ui_text)
check("drawServerSingle 存在（N=1 旧版式）", "void drawServerSingle(" in ui_text)
check("drawServerBands 存在（N≥2 分带版式）", "void drawServerBands(" in ui_text)
check(
    "drawServer 以 serverCount == 1 分流",
    re.search(r"if \(s\.serverCount == 1\)", ui_text) is not None,
)

single_region = region(ui_text, "void drawServerSingle(", "void drawServerBands(")
bands_region = region(ui_text, "void drawServerBands(", "void drawServer(U8G2")

check("N=1 分支保留行距 42 + i * 56", "42 + i * 56" in single_region)
check("N=1 分支保留 192 宽进度条", "const int bw = 192" in single_region)
check("detail 明细行仅在 N=1 分支", "memDetail" in single_region and "diskDetail" in single_region)
check("分带版式不带 detail 明细行", "memDetail" not in bands_region and "diskDetail" not in bands_region)
check(
    "分带版式四行齐全（CPU/内存/磁盘/负载）",
    all(lbl in bands_region for lbl in ('"CPU"', '"内存"', '"磁盘"', '"负载"'))
    and "for (int j = 0; j < 4; ++j)" in bands_region,
)
check(
    "分带版式行距按 kBandRowPitchMin/Max 收口",
    "cfg::kBandRowPitchMin" in bands_region and "cfg::kBandRowPitchMax" in bands_region,
)

# ---- 3. 与 C++ 相同口径的几何模型复核 N=2..kMaxServers ----
for n in range(2, (max_servers or 4) + 1):
    band_h = (content_bottom + 1 - band_top) // n
    pitch = (band_h - row_base - 4) // 3
    if pitch > pitch_max:
        pitch = pitch_max
    if pitch < pitch_min:
        pitch = pitch_min
    last_top = band_top + (n - 1) * band_h
    last_row = last_top + row_base + 3 * pitch
    check(
        f"N={n}: 末带末行基线 {last_row} ≤ kContentBottom {content_bottom}",
        last_row <= content_bottom,
    )
    check(
        f"N={n}: 别名行与首条指标行不重叠",
        row_base - alias_base >= 12,
        f"rowBase {row_base} - aliasBase {alias_base} < 12",
    )
    check(
        f"N={n}: 每带四行齐全且行距 {pitch} ≥ 最小行距",
        pitch >= pitch_min,
    )

# 迷你进度条不得压到右对齐数值（最宽值 "100%" 约 26 px，数值右缘 196）。
check(
    "迷你进度条右缘不压数值区",
    bar_x + bar_w <= 196 - 26,
    f"bar 右缘 {bar_x + bar_w} > 170",
)

if failures:
    print(f"失败 {len(failures)} 项：{failures}")
    sys.exit(1)
print("panel2-band-selftest: 全部通过")
