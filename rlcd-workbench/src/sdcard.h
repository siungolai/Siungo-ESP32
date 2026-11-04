// rlcd-workbench / SD 卡（TF 卡）
//
// 这块板子有一路 1-bit SDMMC：CLK=38 / CMD=21 / D0=39（策划案 §3），
// 引脚不在 2×8 排母上，只引到卡槽。v0.1.x 一直没用它（ADR-0009 定的
// 「不做 SD 卡缓存」），v0.2.0 起只用来**落串口日志的副本**：
//
//   - 不做缓存层：面板数据仍然只走 HTTP，卡上没有业务数据。
//   - 不为省电服务：写卡是耗电的，长时间跑会拖高 %/h。要测 A12 的
//     功耗数字时应当把卡拔掉（或让 begin() 失败），不能边写卡边比数字。
//
// 挂载失败一律不致命：append() 变成空操作，其余功能照常。

#pragma once

namespace sdcard {

// 挂载。返回是否可用；失败原因可用 lastError() 取。
bool begin();

// 挂载成功且最近一次写没出错。
bool ready();

// 追加一行到 /log/YYYYMMDD.log（带时间前缀与 uptime）。未挂载时直接返回。
void append(const char *line);

// 每 5 分钟打一行台账（文件大小），证明数据真的落到了卡上。
void tick();

// 打一行当前状态（state / 路径 / 文件大小）。给首次心跳用：
// setup() 里那几行 `[sd] ...` 在 USB CDC 上抓不到（USJ 复位要重新枚举），
// 所以挂载结果必须在主机已经连上之后再说一遍。
void report();

// "ok" / "mount-failed" / "open-failed" / "write-failed" / "not-mounted"
const char *lastError();

}  // namespace sdcard
