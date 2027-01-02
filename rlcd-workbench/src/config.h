// rlcd-workbench / 硬件常量集中处
//
// 所有引脚与几何尺寸只在这里定义一次。换板、换屏只改这个文件，
// 其他文件不出现裸数字。
//
// 来源：HARDWARE.md §11（官方资料离线归档核实，非本机实测）。
// 串口日志只用 ASCII，这条是仓库约定。

#pragma once

#include <stdint.h>

namespace cfg {

// ---- 显示屏（ST7305，4.2 寸全反射 RLCD）----
// 物理 300x400，实际按 400x300 横屏驱动。u8g2 的 ST7305 驱动是竖屏定义，
// 必须显式传 U8G2_R1 才交换成长边在 X 轴（详见 docs/adr/0001）。
constexpr int kLcdSck = 11;
constexpr int kLcdMosi = 12;
constexpr int kLcdDc = 5;
constexpr int kLcdCs = 40;
constexpr int kLcdRst = 41;
constexpr int kLcdTe = 6;  // 撕裂同步，本项目不用

constexpr int kLcdWidth = 400;   // 逻辑宽（横屏）
constexpr int kLcdHeight = 300;  // 逻辑高（横屏）

// u8g2 的 tile 几何：每 tile 8x8 像素
constexpr int kTileWidth = 38;   // 38*8 = 304 列（>300，末尾补空）
constexpr int kTileHeight = 50;  // 50*8 = 400 行
constexpr int kBufferRowBytes = kTileWidth * 8;  // 304
constexpr int kBufferBytes = kBufferRowBytes * kTileHeight;  // 15200

// SPI 时钟。官方例程用 24 MHz；GPIO 矩阵路径上限约 40 MHz，
// ST7305 写时序要求 >= 30 ns（约 33 MHz），24 MHz 留足余量。
constexpr uint32_t kSpiClockHz = 24000000;

// ---- 按键 ----
constexpr int kKeyBoot = 0;   // 低有效，上电 1 秒内的事件要丢弃（进下载模式）
constexpr int kKeyUser = 18;  // 低有效，内部上拉

// ---- SD 卡（TF 卡槽，v0.2.0 起用来抄一份日志）----
// 1-bit SDMMC：板子只把 CLK/CMD/D0 三根引到卡槽，D1/D2/D3 没接（策划案 §3）。
// 这三根脚都不在 2×8 排母上，也不与屏（11/12/5/40/41/6）、I2C（13/14）、
// 按键（0/18）冲突；GPIO 33-37 是 N16R8 的 OPI PSRAM，同样不相干。
constexpr int kSdClk = 38;
constexpr int kSdCmd = 21;
constexpr int kSdD0 = 39;

// ---- I2C 总线（一条总线挂四颗从设备，地址互不冲突）----
// 注意：与仓库里旧 OLED 工程的 SDA=5 / SCL=4 完全不同 —— 那两颗脚在这块板上
// 是屏幕的 DC 与 TE。详见 HARDWARE.md §11.6。
constexpr int kI2cSda = 13;
constexpr int kI2cScl = 14;
constexpr uint32_t kI2cClockHz = 400000;

constexpr uint8_t kAddrShtc3 = 0x70;   // 温湿度
constexpr uint8_t kAddrRtc = 0x51;     // PCF85063 时钟（M2 第 5 步才用）
constexpr uint8_t kAddrEs8311 = 0x18;  // 音频 codec（v0.1.5 起用于提示音，ADR-0022）
constexpr uint8_t kAddrEs7210 = 0x40;  // 音频 ADC（M13 第①步接回来，ADR-0028）

// ---- I2S 与功放（v0.1.5，docs/adr/0022）----
// 与 ES8311 同一组 I2S。ES8311 与 ES7210 共用这组脚。
// v0.1.5–v0.2.3 只建了 TX 通道；M13 第①步（docs/adr/0028）把 RX 也建起来。
//
// 关键事实：官方 board_cfg.txt 里本板对应的 `Board: S3_Korvo_V2` 块，
// in 只有 `{codec: ES7210}`，**没写 i2s_port** —— 即录音与播放同一个端口
// （I2S_NUM_0 上的 tx + rx 双通道），不是别的板型那样的 port 1。
// 这条读错过一次，改前先看 board_cfg.txt:9。
constexpr int kI2sMclk = 16;
constexpr int kI2sBclk = 9;
constexpr int kI2sWs = 45;
constexpr int kI2sDin = 10;   // 录音方向（ES7210 -> ESP32），M13 起启用
constexpr int kI2sDout = 8;   // 播放方向（ESP32 -> ES8311）
// NS4150B 功放使能。高有效；但**不要自己 toggle** —— esp_codec_dev 的
// disable_when_closed 默认 true，open/close 时驱动会成对开关它（ADR-0022 事实盘点）。
constexpr int kPaCtrl = 46;

// ---- 语音输入通路（M13 第①步，2026-11-05，docs/adr/0028）----
// 板载两颗 MEMS 麦焊死在板上（官方照片丝印 MIC1/MIC2，差分进 ES7210）。
// platformio.ini 从 ADR-0022 起把整条录音路径裁掉了；这一步把驱动与 RX 通道接回来。
//
// 本步的验收边界：**只做到「能录到声音」** —— 开机回环自测（录什么立刻放什么），
// 听见自己说话即通。上传、ASR、切分属于 M13 后续步骤，届时才有 voice.cpp。
//
// 开关是 bringup 仪器，正常固件必须 false：开了会阻塞开机 kVoiceEchoTestMs 毫秒
// （回环本身就是自测，没有别的输出方式能证明「录到了」）。
constexpr bool kVoiceEchoTest = false;
constexpr uint32_t kVoiceEchoTestMs = 5000;

// 麦克风增益。官方 codec_init.c:510 默认 `esp_codec_dev_set_in_gain(record_dev, 30.0)`，
// 而官方例程 07_Audio_Test 用 `CodecPort_SetMicGain(35)` 又高 5 dB。
//
// 实测不用那两个值：30 dB 下正常说话就顶到满量程（peak 28160~32767），
// 12 dB 时同一段话 peak 只有 5355（约 -15.7 dBFS）。18 dB 落在中间，
// peak 约 11374（-9 dBFS）—— 留 9 dB 余量给「凑近说话/大声」的场合。
// 定档方法写在 sound.h 的 echoTest 注释里：**必须只录不放**（`micrec 18`），
// 回环时喇叭就在麦旁边，啸叫会把峰值顶满，量不出真实电平。
constexpr float kVoiceMicGainDb = 18.0f;

// ---- SHTC3 温度补偿 ----
// 官方 BSP 的换算式是 175*raw/65536 - 45 - 4，比数据手册多减 4 °C
// （i2c_equipment.cpp:98，常量 SHTC3_PETP_VOL = 4）。这不是手册要求，
// 是官方例程的取向：先照抄以便对齐官方读数，同时把未补偿值一起打出来。
// 与手持表对不上时，先看这两个数差多少（docs/策划案.md §7 第 9 项）。
constexpr float kShtc3TempOffsetC = -4.0f;

// ---- 采样周期 ----
constexpr uint32_t kSensorPollMs = 60000;  // 温湿度 60 秒一次

// ---- 自发热诊断（做完就删）----
// 开机后先停掉一切重绘，静置 kThermalProbeMs，每 10 秒记录一次板温与芯片温度。
// 目的是把「读数 35 °C」拆成两个来源：SoC 自身热 + 我们自己刷新造成的热。
// 静置期间温度还在涨 -> 是芯片持续发热的余温；掉下来 -> 是重绘贡献的。
constexpr bool kThermalProbe = false;
constexpr uint32_t kThermalProbeMs = 180000;
constexpr uint32_t kThermalProbePeriodMs = 10000;

// ---- 电池采样 ----
// VBAT -- R21 200K --+-- R23 100K -- GND，采样点接 GPIO4（ADC1_CH3）。
// 分压比 100/(200+100) = 1/3，所以还原时乘 3。
constexpr int kBatAdc = 4;
constexpr float kBatteryDivider = 3.0f;
constexpr uint32_t kBatteryPollMs = 60000;

// ---- 电压分档（v0.2.3，ADR-0007 阈值 + ADR-0026 第 11 条行为）----
//
// ADR-0007 定的两档：> 4.05 V 视为 USB 全速，< 3.9 V 视为电池省电，
// **中间 3.9–4.05 V 那条过渡带按省电档走**（错判成省电只是刷新慢一点，
// 错判成全速会让电池在用户以为插着电的时候被抽干，两个错误代价不对称）。
// 到 v0.2.2 为止代码只有「< 3.9 V」这半个条件，而且它只缩短宠物动画窗口。
//
// 这里补两件事：
//   1. 迟滞 —— 状态只能在上、下两个不同阈值处翻转，避免卡在 4.05 V 附近来回跳。
//      进省电看 kEcoEnterV，退全速要等电压高过 kEcoExitV。
//   2. 省电档真的放宽轮询（ADR-0007 承诺过、一直没实现的那一半）。
//
// 注意 ADR-0007 的负面项：USB 5 V 经 buck 降到 3.3 V，电池侧采样点在 USB
// 供电时并不反映 5 V，所以**「全速档长期不出现」是预期行为，不是 bug**。
// 电池满电 4.12 V 以上、或正在充时才会短暂看到它。
constexpr float kEcoEnterV = 4.05f;  // <= 此值进入省电档
constexpr float kEcoExitV = 4.10f;   // >  此值退回全速档（迟滞带宽 50 mV）
constexpr float kPackValidV = 0.5f;  // 低于此值视为没读到（沿用旧判定的下限）

// 省电档的轮询周期：快照 15 s → 60 s，待办 5 min → 15 min（ADR-0026 第 11 条）。
// 夜间档的周期更长，两者同时成立时取更长的那个（见 main.cpp setPollBase）。
constexpr uint32_t kEcoSnapshotPollMs = 60000;
constexpr uint32_t kEcoTodoPollMs = 900000;

// bring-up 开关：板子插着 USB 时电压通常顶在 4.1 V 以上，省电档自然触发不了。
// 打开它等于假装电压读数是 3.8 V，用来在没有放电条件时验行为。**提交前必须回到 false。**
constexpr bool kEcoForceTest = false;

// 电压 -> 电量百分比：四点三段折线（v0.1.2 起，见 ADR-0018）。
//
// 官方例程在 3.00–4.12 V 之间画一条直线。这条直线在屏幕上会把一次真实放电
// 画成「先猛掉、中段几乎不动、最后又猛掉」——因为锂电中段电压几乎是平的，
// 而电量还在掉。折线把这件事倒过来：中段每伏对应更多百分点，底部每伏对应更少。
//
// 四个锚点**没有一个是实测的**，全是工程近似。真要做准只有一条路：对本板做
// 一次完整放电记录（ADR-0018 记了这条路）。锚点少的好处是替换时清楚该换哪几个数。
constexpr float kSocKnotV[] = {3.00f, 3.60f, 3.90f, 4.12f};
constexpr int kSocKnotPct[] = {0, 25, 70, 100};
constexpr int kSocKnotCount = static_cast<int>(sizeof(kSocKnotV) / sizeof(kSocKnotV[0]));

// 显示死区（v0.1.2）：|新读数 - 当前显示值| 达到阈值才更新屏幕上的数字。
//
// 阈值按百分比定，不按毫伏定 —— 换成折线之后，同样是 2%：在中段只值约 13 mV
// （3.90–3.60 V 段，45 个百分点挤在 300 mV 里），到底部却值约 48 mV
// （3.60–3.00 V 段，25 个百分点摊在 600 mV 上）。按毫伏设阈值，两个区间的
// 实际效果会差近四倍。
// 低电量段收紧到 1%：那时候「还能撑多久」比「数字稳不稳」重要，晚一拍才显示
// 5% 会让人以为还够用，然后设备熄了。
constexpr int kBatDeadbandPct = 2;
constexpr int kBatDeadbandLowPct = 1;
constexpr int kBatDeadbandLowMax = 10;  // 当前显示值 <= 此值时改用低电量死区

// ---- WiFi ----
// 凭据写在 gitignored 的 secrets/secrets.h，不在这里。
constexpr uint32_t kWifiTickMs = 100;              // 状态机轮询间隔
constexpr uint32_t kWifiAttemptTimeoutMs = 15000;  // 单次连接尝试多久算超时
constexpr uint32_t kWifiBackoffMinMs = 5000;       // 第一次重试等 5 s
constexpr uint32_t kWifiBackoffMaxMs = 60000;      // 退避上限 60 s（5/10/20/40/60）

// bringup 专用：非 0 时在开机 N 毫秒处主动断开一次，用来验证
// Trying -> Waiting -> Trying 这条重连链。正常固件保持 0。
// 为什么要留这个开关：拔路由器是最真实的验证，但不可能每次都去拔；
// 软件断开走的是同一段状态机代码，能把「掉线后被重连逻辑捞回来」这条路径跑通。
constexpr uint32_t kWifiDropTestMs = 0;

// ---- 时间 ----
// 时区名取自 src/tz.cpp 的内置表（newlib 没有 zoneinfo，见该文件头注释）。
// 名字不在表里会回落到 UTC 并置 invalid，不会静默当成 UTC。
constexpr const char *kTimeZoneName = "Asia/Shanghai";

// NTP 只负责给 UTC，本地化由 tz 表算，所以传 0 偏移。
constexpr const char *kNtpServer1 = "ntp.aliyun.com";
constexpr const char *kNtpServer2 = "ntp1.aliyun.com";
constexpr const char *kNtpServer3 = "cn.pool.ntp.org";

// 校时周期：开机一次 + 之后每 24 小时一次。
// 不是「只跑一次就再也不管」—— RTC 的日累积误差会一直涨。
constexpr uint32_t kResyncIntervalMs = 24u * 60u * 60u * 1000u;
constexpr uint32_t kNtpWaitTimeoutMs = 20000;      // 发起 SNTP 后最多等这么久
constexpr int64_t kTimeSanityEpoch = 1700000000;   // 2023-11-15，低于它说明系统时间还没设

// ---- 服务器快照 ----
// 契约冻结在 status-oled3/docs/adr/0012；本项目议定扩到 22 字段（加 svc_select /
// svc_wb / svc_ma12，见 ADR-0014）。设备端按字段名取值，不建偏移表。
// 真实主机名是**资产**，不该跟着代码进公开仓库：六个探针里有一个是第三方主机
// 加非标端口，写进来等于替别人广播「这个地址开放 11948」。所以这里只留占位符，
// 真值放 gitignored 的 secrets/secrets.h（issue #86 敏感信息文件夹）。
// 没有 secrets.h 也能编译（走占位符）—— clone 下来想先看屏幕点亮，不该被凭据卡住。
#if __has_include("secrets.h")
#include "secrets.h"
#endif
#ifndef RLCD_DATA_HOST
#define RLCD_DATA_HOST "example.com"
#endif
// 旧探针目标宏（issue #48 起不再作为屏上 label）：真实域名 / 第三方 host:port 只在
// gitignored 的 secrets.h，屏上显示走下方 RLCD_LABEL_* 别名。这里保留 #ifndef 占位
// 与本地 secrets.h 兼容，源码不再引用这些宏。
#ifndef RLCD_PROBE_WEB
#define RLCD_PROBE_WEB "www.example.com"
#endif
#ifndef RLCD_PROBE_SELECT
#define RLCD_PROBE_SELECT "select.example.com"
#endif
#ifndef RLCD_PROBE_WB
#define RLCD_PROBE_WB "wb.example.com"
#endif
#ifndef RLCD_PROBE_MA12
#define RLCD_PROBE_MA12 "your-tcp-host.example:0000"
#endif

// ---- 面板二右栏屏上别名（issue #48 去资料敏感化）----
// 别名与真实探针目标解耦：屏上只显示别名；真实域名 / 第三方 host:port / 接口路径
// 不上屏、不进串口日志。默认值集中在这里，本地 secrets.h 可用同名宏覆盖。
#ifndef RLCD_LABEL_WEB
#define RLCD_LABEL_WEB "站点A"
#endif
#ifndef RLCD_LABEL_SELECT
#define RLCD_LABEL_SELECT "站点B"
#endif
#ifndef RLCD_LABEL_WB
#define RLCD_LABEL_WB "网关"
#endif
#ifndef RLCD_LABEL_API
#define RLCD_LABEL_API "照片"
#endif
#ifndef RLCD_LABEL_UPLOAD
#define RLCD_LABEL_UPLOAD "健康"
#endif
#ifndef RLCD_LABEL_MA12
#define RLCD_LABEL_MA12 "外联"
#endif

constexpr const char *kDataHost = RLCD_DATA_HOST;
constexpr const char *kLabelWeb = RLCD_LABEL_WEB;
constexpr const char *kLabelSelect = RLCD_LABEL_SELECT;
constexpr const char *kLabelWb = RLCD_LABEL_WB;
constexpr const char *kLabelApi = RLCD_LABEL_API;
constexpr const char *kLabelUpload = RLCD_LABEL_UPLOAD;
constexpr const char *kLabelMa12 = RLCD_LABEL_MA12;
constexpr const char *kSnapshotPath = "/status/snapshot.json";
constexpr const char *kMonitorKeyHeader = "X-Monitor-Key";

// ---- 多服务器（issue #49，左栏按台分页）----
// 最多 kMaxServers 台；RLCD_SERVER_COUNT 未定义 = 1。真实 host/key 只在 gitignored
// secrets.h，这里只留占位与缺省别名。server 0 未单独配 host 时回退 RLCD_DATA_HOST。
constexpr int kMaxServers = 4;
#ifndef RLCD_SERVER_COUNT
#define RLCD_SERVER_COUNT 1
#endif
constexpr int kServerCountRaw = RLCD_SERVER_COUNT;
// 越界（<1 或 >4）一律忽略，kServerCount 回退缺省 1（不截断到 kMaxServers）；
// snapshot::begin() 会在开机串口打一行 out-of-range，不静默。
constexpr int kServerCount =
    (kServerCountRaw >= 1 && kServerCountRaw <= kMaxServers) ? kServerCountRaw : 1;
constexpr bool kServerCountOutOfRange = (kServerCountRaw < 1 || kServerCountRaw > kMaxServers);

// 服务器屏上别名（缺省 主机A/B/C/D；本地 secrets.h 可用 RLCD_SERVER_i_ALIAS 覆盖）。
#ifndef RLCD_SERVER_0_ALIAS
#define RLCD_SERVER_0_ALIAS "主机A"
#endif
#ifndef RLCD_SERVER_1_ALIAS
#define RLCD_SERVER_1_ALIAS "主机B"
#endif
#ifndef RLCD_SERVER_2_ALIAS
#define RLCD_SERVER_2_ALIAS "主机C"
#endif
#ifndef RLCD_SERVER_3_ALIAS
#define RLCD_SERVER_3_ALIAS "主机D"
#endif
constexpr const char *kServerAlias[kMaxServers] = {
    RLCD_SERVER_0_ALIAS, RLCD_SERVER_1_ALIAS, RLCD_SERVER_2_ALIAS, RLCD_SERVER_3_ALIAS};

constexpr uint32_t kSnapshotPollMs = 15000;   // 单台基线轮询间隔
// 停更阈值按台数自适应：max(60000, 15000×N×2)。N=1/2 → 60 s，N=3 → 90 s，N=4 → 120 s。
// 多台轮转时单台实际周期约 15 s×N，阈值随 N 放宽，避免被误判停更。
constexpr uint32_t kSnapshotStaleMs =
    (30000u * (uint32_t)kServerCount >= 60000u) ? 30000u * (uint32_t)kServerCount : 60000u;
// 失败退避：15 -> 30 -> 60 -> 120 s 封顶。服务器挂了的时候不该每 15 秒去敲
// 一次门 —— 既费电，又把日志刷成一片「fail」。
constexpr uint32_t kSnapshotBackoffMaxMs = 120000;
constexpr uint32_t kHttpTimeoutMs = 8000;
constexpr uint32_t kHttpResponseMax = 1024;   // 与 status-oled3 一致；超了就是契约坏了

// ---- 面板二左栏分带版式（issue #85，N≥2 同屏多台）----
// N=1 不用这些：走原单台版式（ui.cpp 的 42 + i×56 行距 / 192 宽进度条），逐像素不变。
// 带区从 kBandTop 到 kContentBottom，按 kServerCount 均分；每带 = 脱敏别名行 +
// CPU/内存/磁盘/负载四行紧凑指标（标签 + 数值 + 迷你进度条），detail 明细行仅 N=1
// 放得下。bandH 与指标行距在 ui.cpp 内由这些常量推导；tools/panel2-band-selftest.py
// 用同一模型锁定 N=2..4 末带底部 ≤ kContentBottom、四行齐全、N=1 走旧版式分支。
constexpr int kBandTop = 42;          // 首条带顶部（页头基线 38 之下）
constexpr int kBandAliasBase = 9;     // 别名行基线（相对带顶）
constexpr int kBandRowBase = 22;      // 首条指标行基线（相对带顶）
constexpr int kBandRowPitchMin = 11;  // 指标行最小行距（N=4 时 11 px 仍不叠字）
constexpr int kBandRowPitchMax = 24;  // 指标行最大行距（N=2 不必撑满整带）
constexpr int kBandBarX = 36;         // 迷你进度条 x（标签两字宽 24 px 之后）
constexpr int kBandBarW = 84;
constexpr int kBandBarH = 5;

// ---- 待办（M8，ADR-0020 取代 ADR-0006）----
// 数据源换成网站的设备摘要端点：只读、服务端已经把「只取未完成 + 到期窗口
// [本周一−14 天, 本周日] + 逾期置顶排序 + 上限 6 条」算好，设备只负责画。
//
// 5 分钟一次：服务端 SQLite 是单连接（SetMaxOpenConns(1)），30 秒一次只会
// 排在自己后面；文档的 30 秒是按插电常驻牌写的，这块板用电池。
// 停更 30 分钟：5 分钟一次的话，错过一轮就报停更等于把「偶尔抖一下」变成
// 屏上的事故；6 轮才算真停了。
constexpr const char *kTodoPath = "/api/todo-device";
constexpr const char *kTodoKeyHeader = "X-Todo-Device-Key";
constexpr uint32_t kTodoPollMs = 300000;
constexpr uint32_t kTodoStaleMs = 1800000;
// 失败退避 30 s 起、300 s 封顶：失败时反而比正常周期更密，是为了「网络刚恢复
// 就尽快捞回来」——正常的 5 分钟周期会让恢复晚一个周期。
constexpr uint32_t kTodoBackoffMinMs = 30000;
constexpr uint32_t kTodoBackoffMaxMs = 300000;
// 认证/部署类错误（401/403/404/405）判「人工得管」，但不停止轮询：
// 服务端把 key 配好、或把端点部署上去之后，设备应该自己恢复，而不是等重烧。
constexpr uint32_t kTodoSlowProbeMs = 1800000;
constexpr uint32_t kTodoConnectTimeoutMs = 3000;
// 2048：最坏响应约 1.27 KB（6 条中文标题 + 行程块），1024 会截断成非法 JSON，
// 看起来像服务端坏了。与快照的 1024 分家，那条路径的契约没变。
constexpr uint32_t kTodoResponseMax = 2048;

// ---- 时序 ----
constexpr uint32_t kBootKeyIgnoreMs = 1000;  // 上电后丢弃 BOOT 事件的窗口
constexpr uint32_t kHpmSettleMs = 100;       // 切 HPM 后等画面稳定再写（自定值，待实测校正）

// ---- 空闲省电 ----
// 无按键、无数据变化超过这个时长就切 LPM（0x39），有交互立刻切回 HPM（0x38）。
constexpr uint32_t kIdleToLpmMs = 30000;  // docs/adr/0005

// ---- 主循环让出（v0.2.0 第①步，docs/adr/0025）----
// 按键扫描周期。multi_button 的 tick 周期，也是主循环里**最短**的节拍：
// 次短的是 WiFi 状态机 100 ms、宠物动画窗口 125 ms，所以 5 ms 一旦成立，
// 其余节拍都不会被饿着。改它要连带复核多击/长按的时间常数。
constexpr uint32_t kKeyScanMs = 5;
// 单次让出的上限（ADR-0025 硬约束 2）。当前被 kKeyScanMs 压住其实用不到，
// 留着是为了「按键改 GPIO 中断」之后这一行不必再动 —— 那次改动之后 5 ms 不再是
// 最短节拍，上限会立刻变成真正起作用的那一条。
constexpr uint32_t kMaxYieldMs = 1000;
// 对比度 5 档。两条路径改同一个值、写同一份 NVS：面板上 BOOT 长按的热键
// 与关于页设置版面里的「BOOT 长按 = 切换选中行选项」（docs/adr/0017）。
// 编码见 RlcdDisplay::setContrast。
constexpr uint8_t kContrastLevels[] = {40, 50, 60, 70, 80};
constexpr uint8_t kContrastCount = sizeof(kContrastLevels) / sizeof(kContrastLevels[0]);
constexpr uint8_t kContrastDefaultIdx = 2;  // 第 3 档 = 60，M0 实测可见变化
constexpr uint16_t kContrastHintMs = 2000;  // 角落「对比度 3/5」显示时长

// ---- 声音（v0.1.5，docs/adr/0022）----
// 本板没有蜂鸣器（README「这块板值得知道的几件事」）。出声只有一条路：
// ES8311 -> NS4150B（CTRL=GPIO46）-> MX1.25 外接喇叭。
//
// 三项设置都是两档，编码统一为 0 = 开、1 = 关。默认全部为「开」——
// 这是用户 2026-10-27 的决定，代价是一上电就进入「每小时响一声」，
// 由夜间静音窗兜底，不至于半夜开机就响。
constexpr uint8_t kSoundCount = 2;
constexpr uint8_t kSwitchOn = 0;
constexpr uint8_t kSwitchOff = 1;

// 夜间时段：开工时刻与收工时刻（本地小时）。
// 这是**全系统唯一的时段判断点** —— 整点报时那一项的代码里不存在任何
// 小时数常量（ADR-0022 决策 §0）。加新的声音类型时自动继承这个窗。
//
// v0.2.0 起（docs/adr/0026）：这两个常量的管辖范围从「静音」升级为「夜间档」，
// 声音只是它的一个后果。名字保留 kQuiet* 是为了不写 NVS 迁移代码、也不动
// v0.1.5 以来的日志字段名 —— 日志是历史记录，改字段名等于让旧日志读不懂。
constexpr uint8_t kQuietStartHour = 21;
constexpr uint8_t kQuietEndHour = 8;

// ---- 夜间档内的三档降级（v0.2.0 第②步，docs/adr/0026 §5 / §8）----
//
// 每一条都在表达同一个意思：**这个设备在夜里没人看屏**。
// 白天这几项必须保持原值 —— 它们是「随时有人在看」的假设换来的响应速度，
// 而 ADR-0026 的前提是那个假设在 21:00–08:00 不成立。
//
// 快照 15 s -> 10 min、待办 5 min -> 30 min：两个数量级。这两个数不是拍的，
// 是按「一天下来省掉的请求数」与「夜里的数据延迟还能忍多久」两头夹出来的：
//   快照 10 min  = 每小时 6 次（白天 240 次）
//   待办 30 min  = 每小时 2 次（白天 12 次）
// 再放宽就没有「夜里的读数」可言了（待办拖到 1 小时，第二天早上看到的是
// 一小时前的排序）；再收紧则省下的电量会被往返 WiFi 的唤醒开销吃掉。
constexpr uint32_t kNightSnapshotPollMs = 10u * 60u * 1000u;
constexpr uint32_t kNightTodoPollMs = 30u * 60u * 1000u;

// 夜间档内任意按键 -> 回到全速 60 秒（ADR-0026 §8）。
// 60 秒的来源：比一次「看时间 + 翻两页 + 改个设置」长，又不至于让用户
// 忘了它在夜里还在全速跑；且必须**足够长到能走完整套按键流程** ——
// 若只有 10 秒，用户进设置版面按两下就掉回夜间档，屏上又在 1 分钟后才变。
constexpr uint32_t kNightWakeHoldMs = 60u * 1000u;

// bringup 开关：强制认定「现在就是夜间档」，忽略小时数。
//
// 为什么需要它：21:00–08:00 这个窗口决定了验证必须等到晚上 —— 而 A15 的四条
// 断言（秒针消失 / 分钟跳 / 轮询拉长 / 按键唤醒）每一条都只看行为，与
// 「现在几点」无关。改成白天也能验，才不至于把一个 bug 拖到晚上才发现。
//
// 用法与 cfg::kThermalProbe 一致：验证时改 true、烧写、抓日志，然后**必须
// 改回 false 再烧一次** —— 提交进仓库的永远是 false。
constexpr bool kNightForceTest = false;

// 提示音参数。两声「嘀嘀」共 340 ms：150 ms 响 + 40 ms 静 + 150 ms 响。
// 采样率 16 kHz 与官方 BSP 一致（24 kHz 是小智协议的需求，本次不涉及）。
//
// ⚠️ **为什么是 150 ms 而不是 60 ms —— m01063 上板实测的教训**：
// 原来两声各 60 ms（全长 150 ms），在设置版面里连按五次长按切档，
// **只有第一声听得见，后四声全哑**。而同样五次 playChime() 放在 setup()
// 里连播却全响，串口每次都是 say=1（esp_codec_dev_write 返回成功）。
// 把试听换成 300 ms 长音后连响五次全响 —— 结论是**短音被吃掉了**，不是链路坏。
//
// 机理：每次出声都要 open → write → delay → close 一整趟。150 ms 的数据在
// 16 kHz 双声道 16 bit 下只有 4800 B，而 I2S DMA 缓冲 + kPaSettleMs 建立的
// 固定开销吃掉了开头一段；写入被排到 close 之后才真正出到功放，
// 而 close() 会立刻断功放（disable_when_closed）。长音长到覆盖掉固定开销
// 就听得见，短音就被整段吞没。
//
// 150 ms 是权衡结果：够长到稳定出声，又短到不像闹钟。
constexpr uint32_t kChimeSampleRate = 16000;
constexpr uint32_t kChimeToneMs = 150;
constexpr uint32_t kChimeGapMs = 40;
constexpr uint32_t kChimeFlushMs = 60;    // 关流前等数据放完，见 closeStream()
constexpr uint16_t kChimeHz = 2700;      // 8 Ω 2 W 喇叭上足够响，且不与语音重叠
constexpr uint8_t kChimeAmplitude = 60;   // 占满量程的百分比，留余量防削顶

// 输出音量五档（v0.1.6，docs/adr/0024；取代 ADR-0023 的 DAC 档位表）。
//
// 为什么换机制：ADR-0023 的五档是喂给 esp_codec_dev 的 0..100，按库里那张表
// 换算，40→95 应当跨 27.5 dB（reg = V + 86.2，每个 reg 0.5 dB）。可实测五档
// 听感一样。27.5 dB 是「差 5 倍以上」的量级，听不出来说明这条路上有个环节
// 我们无法用代码证明它到底生效了 —— 而听不出来的指标没法验收。
//
// 所以改到数字域：DAC 固定停在 85（v0.1.5 唯一被实测证明听得见的那个值），
// 档位只改 PCM 的幅度。增益写在源码里就是真的，可以拿采样值逐点核对。
// 代价记在这里：这是**降低**上限的做法，最大档不会比 v0.1.5 更响。
//
// 档间距 4 dB：3 dB 是「刚能听出」的门槛，4 dB 稳定可辨；再大塞不进余量（见下）。
// 五档跨 16 dB，两端幅度相差约 6.3 倍。
//
// 余量：kChimeAmplitude 是 60%，+4 dB 后是 95%（60 × 1.585），不削顶。
// 最大档没做成 +6 dB 就是为了这个 —— 那会是 120%，削顶的爆音比小声更糟。
//
// 顺序是「从小声到大声」，索引 3 = 0 dB 恰好等于 v0.1.5 的听感：
// 老设备升级后默认音量不变。
constexpr int kVolumeDb[] = {-12, -8, -4, 0, 4};
constexpr uint8_t kVolumeCount = sizeof(kVolumeDb) / sizeof(kVolumeDb[0]);
constexpr uint8_t kVolumeDefaultIdx = 3;  // = 0 dB，见上

// 每档的线性增益，单位千分比，由 10^(dB/20) 预先算好写死。
// 不把浮点运算放进音频路径：pushSquare 每 8 ms 生成一块 PCM，
// 而这五个值永远不变，运行时再算一遍既慢又不便于核对。
constexpr int kVolumeGainPermille[] = {251, 398, 631, 1000, 1585};

// 写进 DAC 的固定档位（esp_codec_dev 的 0..100 量纲）。
// 写值时机仍然是**每次 esp_codec_dev_open() 之后都必须写一遍**，这不是可选的：
// es8311.c:243 的 suspend() 会把 DAC_REG32 清成 0x00（约 -95.5 dB），而
// esp_codec_dev_open() 每次都先 suspend 再 start、start 不恢复它。
// 不显式设 = 每次开流都是静音，且 write() 依然返回成功。
constexpr int kVolumeCodecLevel = 85;

// bringup 自检：非 false 时开机先长鸣 1 秒。
// 存在理由与 kThermalProbe 相同 —— 声音链路不走官方 codec_board，
// 拼错 if 层结构的症状是「无声」而不是「报错」，需要一个确定的发声源来证伪。
//
// v0.1.5 上板已通过：第一版写这套 codec 配置时「一切正常却不出声」，
// 根因是自己多加的 mclk_div=256 / no_dac_ref=true 与漏设 hw_gain，
// 对齐官方 codec_init.c 的字段集后出声。留这个开关方便下次回归。
constexpr bool kSoundSelfTest = false;
constexpr uint32_t kSoundSelfTestMs = 1000;

// ---- 设置注册表（v0.1.1，docs/adr/0017）----
// Preferences 的 namespace 名。只放「一项一个 key」的小配置，不放大数据。
constexpr const char *kSettingsNamespace = "rlcd";
// 生效钩子：settings.cpp 不认显示层，由 main.cpp 在 setup() 里挂上
// RlcdDisplay::setContrast。nullptr 时设置模块只改值不生效（自检可跑）。
// 放在 namespace 外面：函数指针要能在 main.cpp 里被取地址赋值，
// 而成员钩子会让 settings.cpp 反向依赖显示层。
// 只声明不定义 —— 定义在 settings.cpp。放定义会撞
// 「multiple definition of cfg_g_lcd_setContrast」：每个 include config.h 的
// 翻译单元都会各自拿到一份。
}  // namespace cfg

extern void (*cfg_g_lcd_setContrast)(uint8_t);

// ---- 声音三项的生效钩子（v0.1.5，docs/adr/0022 决策 §4）----
//
// 与 cfg_g_lcd_setContrast 同手法、反方向：对比度是「设置层推给显示层」，
// 声音是「设置层记状态，主循环来取」。三个 setter 只写模块内的静态标志，
// 不出声；真正的响由 main.cpp 在 loop 里调用 sound::playChime()。
//
// 为什么不直接在 apply 里调 sound::playChime()：
//   settings 这一层刻意不认识显示层，也不该认识音频层（settings.cpp 头注释）。
//   而且 loadAll() 会逐项 apply —— 上电时叫一声不是用户按的，是固件自己叫的。
//
// 定义在 settings.cpp（与 cfg_g_lcd_setContrast 同理，放头文件会 multiple definition）。
void cfg_g_sound_setMaster(bool on);
void cfg_g_sound_setChime(bool on);
void cfg_g_sound_setQuiet(bool on);

// 音量是唯一一个「有值」而不是「开关」的声音项（docs/adr/0023）。
// 同样只记状态不出声：切档时的试听由 main.cpp 的 previewSoundSetting() 驱动。
void cfg_g_sound_setVolume(uint8_t idx);

// 供 main.cpp 读取的判定树入参（ADR-0022 决策 §0 的四层判定要用的前三项）。
// 第四层「到点了」由 main.cpp 自己从 workclock 取。
bool cfg_g_sound_master();
bool cfg_g_sound_chime();
bool cfg_g_sound_quiet();

// 当前音量档位索引（0..kVolumeCount-1）。sound.cpp 每次 open 之后按它取
// kVolumeGainPermille[idx] 定 PCM 幅度，DAC 则固定写 kVolumeCodecLevel。
// 越界时 settings 层已回落到默认档，这里再兜一层，宁可响错响度也不能乘野值。
uint8_t cfg_g_sound_volume();

namespace cfg {

// ---- 界面几何（全部来自 docs/策划案.md §4.2 / §4.3 / §4.4 的实测字宽）----
constexpr int kHeaderH = 24;
constexpr int kFooterH = 22;
constexpr int kContentTop = kHeaderH + 1;                 // 25（页首下面一条分隔线）
constexpr int kContentBottom = kLcdHeight - kFooterH - 1;  // 277
constexpr int kSplitX = 200;                               // 两栏等宽，各 200 px
constexpr int kMarginL = 4;
constexpr int kMarginR = kLcdWidth - 4;  // 396

// ---- 日历（三行滚动窗口，docs/adr/0016）----
constexpr int kCalTop = 49;        // 第一行格子顶
constexpr int kCalRowH = 20;       // 格高
constexpr int kCalRowPitch = 21;   // 行距
constexpr int kCalCellW = 26;      // 格宽
constexpr int kCalColPitch = 27;   // 列距
constexpr int kCalRows = 3;
constexpr int kCalLeft = 204;      // 右栏 x

// ---- 待办（6 槽位）----
constexpr int kTodoSlots = 6;
constexpr int kTodoTop = 126;
constexpr int kTodoPitch = 25;

}  // namespace cfg
