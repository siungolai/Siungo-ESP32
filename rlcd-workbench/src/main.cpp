// rlcd-workbench / 主程序（M2：接真实传感器）
//
// M1 的页面骨架与两键六手势已完成。M2 起逐步把 fillFakeData() 里的假数据换成
// 真值，顺序是：I2C 总线与 SHTC3 温湿度 → 电量 → WiFi → 服务器数据 → RTC + NTP。
// 本文件的职责仍是：状态机（面板 / 关于页 / 对比度）、按键分发、刷新与省电策略。

#include <Arduino.h>
#include <esp_system.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "clock.h"
#include "battery.h"
#include "config.h"
#include "i2c.h"
#include "input.h"
#include "rlcd.h"
#include "shtc3.h"
#include "snapshot.h"
#include "timesync.h"
#include "timeutil.h"
#include "ai.h"
#include "todo.h"
#include "version.h"
#include "tz.h"
#include "ui.h"
#include "net_wifi.h"
#include "pet.h"
#include "sdcard.h"
#include "settings.h"
#include "sound.h"

namespace {

RlcdDisplay g_lcd(cfg::kLcdSck, cfg::kLcdMosi, cfg::kLcdDc, cfg::kLcdCs, cfg::kLcdRst);
AppState g_state;

// 相对到期换算缓存（issue #25）：见 syncTodoToState() 内的说明。这里只放缓存值与
// 签名快照；长度对齐 TodoItem.due(16) / todo::kTodayCap / todo::kDueCap。
char g_todoRelCache[cfg::kTodoSlots][16] = {};
int g_todoCachedBadRows = -1;  // -1 = 还没有缓存过，首跑强制全量重算
bool g_todoCachedValid = false;
uint32_t g_todoCachedPollCount = 0;
uint32_t g_todoCachedFetchedMs = 0;
int g_todoCachedBadRowsBase = -1;
char g_todoCachedToday[todo::kTodayCap] = {};
int g_todoCachedYear = -1, g_todoCachedMonth = -1, g_todoCachedDay = -1;
char g_todoCachedDue[cfg::kTodoSlots][todo::kDueCap] = {};

// 对比度档位现在由 settings 注册表持有（v0.1.1，docs/adr/0017），
// 这里只留热键 toast 的截止时间。
uint32_t g_contrastHintUntil = 0;
uint32_t g_bootHintUntil = 0;
uint32_t g_lastActivityMs = 0;
uint32_t g_lastSecond = 0;
// 声音（v0.1.5，docs/adr/0022 决策 §4）。
// g_lastSoundHour：上一秒那一跳观察到的本地小时数。整点判定用它而不是
// minuteTicked —— 后者的写法是「新分钟 != 旧分钟」，而主循环被堵满 60 分钟
// 时新旧分钟恰好相等，会整点漏掉。比小时数则堵 3 小时只响一次、堵 61 分钟也响。
// g_soundHourSeeded：第一秒那份观察值没有「上一跳」可比，先落一次种子，
// 否则开机那一秒会把当前小时误判成「刚跨过一个整点」。
int g_lastSoundHour = -1;
bool g_soundHourSeeded = false;uint32_t g_lastSensorMs = 0;
uint32_t g_lastBatteryMs = 0;
uint32_t g_lastWifiMs = 0;
uint32_t g_heartbeatMs = 0;   // 60 s 心跳
uint32_t g_heapMin = 0;        // 启动以来最小可用堆，A4b 看漂移
bool g_lpm = false;
bool g_dirty = true;

// 前向声明：按键分发（本文件第 846 行附近）在函数体定义之前就要调用它。
// 只声明不定义在这里，定义在 maybeChime() 旁边 —— 那一块是声音相关的整体。
void previewSoundSetting();

// ---- 夜间档（v0.2.0 第②步，docs/adr/0026）----
//
// g_night：夜间档当前是否**生效**（= 总闸开 且 落在 21:00-08:00 且 不在按键唤醒的
// 60 秒宽限内）。它是这三个条件的合取，不是「几点了」这一个事实 —— 所以每次
// 变化都要走一次显式的 enter/exit，而不是随手读时钟自己算。
//
// g_nightWakeUntil：夜间档内按键后的宽限截止时刻（ADR-0026 §8）。
// g_minuteTickNow：本轮秒节拍是否跨过了分钟。夜间档的呈现只认这一个节拍
//   （ADR-0026 §5：轮询到新数据不得立刻触发重绘），所以它必须是「本轮」，不能
//   是「这一秒」—— 否则一个 300 ms 内跑完的多轮循环会连着重画好几次。
bool g_night = false;
uint32_t g_nightWakeUntil = 0;
bool g_minuteTickNow = false;

// g_eco：电压分档落在省电档（v0.2.3，ADR-0007 阈值 + ADR-0026 第 11 条）。
// 与 g_night 是两个独立的省电维度：夜间档按钟点，省电档按电压。
// 两者可以同时成立，此时轮询取更长的那个周期（setPollBase 里处理）。
bool g_eco = false;
// 当前实际生效的轮询周期（只由 setPollBase 写入，供日志与心跳读取）。
uint32_t g_pollSnapMs = cfg::kSnapshotPollMs;
uint32_t g_pollTodoMs = cfg::kTodoPollMs;

// isQuietHour() 定义在文件后半（声音那一块），但夜间档判定在 noteActivity()
// 就要用 —— 而夜间档与声音共用同一份时段常量，所以这里只借它一个函数名。
bool isQuietHour(int hour);
void setPollBase(bool night, bool eco);
void updatePowerTier(float packV);

// ---- 宠物（v0.1.3，docs/adr/0019）----
// g_packV：电池端电压（V），0 = 还没读到。动画档位用它（决定 9）。
// 不能拿 g_state.batteryPct 代替 —— 那是「过了显示死区之后的百分比」，
// 而电压分档要的是原始值：4.05 V 和 3.90 V 可能显示成同一个百分比。
float g_packV = 0;
uint32_t g_lastAnimMs = 0;  // 8 Hz 窗口内上一帧的时刻
uint8_t g_panelHz = 1;      // 0xB2 当前档位，与 g_lcd.panelHz() 对齐
pet::Mood g_lastPetMood = pet::Mood::Idle;
bool g_petMoodLogged = false;  // 第一次一定打，之后只在变化时打
bool g_logNextPaint = false;
bool g_sensorOk = false;
// g_batteryOk 已删除（v0.1.2）：它从 lcd 之前就被赋值、全仓没有任何读取点，
// 而「电量未知」现在由 g_state.batteryPct < 0 表达 —— 两个真相源比没有更糟。
bool g_dropTestDone = false;
timesync::Source g_lastTimeSource = timesync::Source::None;

void logLine(const char *fmt, ...) {
  char buf[128];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.println(buf);
  // 同一行再抄一份到 SD 卡（v0.2.0）。没插卡时 append() 是空操作，
  // 所以这里不必判断 —— 也不该判断：判断了就得多维护一条分支。
  sdcard::append(buf);
}

// 把工作时钟的时间抄进 UI 状态。
//
// M1 之前这里没有这一步：每秒只写 g_state.second，于是分和时永远停在
// 开机灌进去的 10:22 —— 秒在跳、分钟不动。进位逻辑现在统一在
// workclock / tu::addOneSecond 里，主程序只在秒边界搬运结果。
void syncClockToState() {
  const tu::DT &t = workclock::now();
  g_state.year = t.year;
  g_state.month = t.month;
  g_state.day = t.day;
  g_state.weekday = t.weekday;
  g_state.hour = t.hour;
  g_state.minute = t.minute;
  g_state.second = t.second;
}

// ---- 时间进位自检 ----
//
// 分钟进位在屏幕上一眼能看见，跨天 / 跨月 / 跨年 / 闰年进位看不出来。
// 用户原话「顺带检查一下时间进位的逻辑」——把边界在开机时全跑一遍，
// 结果直接打进串口，不靠肉眼看表。
//
// 星期几的期望值是从 2026-10-22 = 周四倒推的，不是抄的常量。

struct ClockCase {
  const char *name;
  int y, mo, d, wd, h, mi, s;
  int ey, emo, ed, ewd, eh, emi, es;
};

void clockSelfTest() {
  static const ClockCase cases[] = {
      // name                 起始                                    期望
      {"sec->min",       2026, 10, 22, 4, 10, 22, 59,  2026, 10, 22, 4, 10, 23, 0},
      {"min->hour",      2026, 10, 22, 4, 10, 59, 59,  2026, 10, 22, 4, 11,  0, 0},
      {"hour->day",      2026, 10, 22, 4, 23, 59, 59,  2026, 10, 23, 5,  0,  0, 0},
      {"31->next month", 2026, 10, 31, 6, 23, 59, 59,  2026, 11,  1, 7,  0,  0, 0},
      {"30->next month", 2026, 11, 30, 1, 23, 59, 59,  2026, 12,  1, 2,  0,  0, 0},
      {"year roll",      2026, 12, 31, 4, 23, 59, 59,  2027,  1,  1, 5,  0,  0, 0},
      {"leap 2/28",      2028,  2, 28, 1, 23, 59, 59,  2028,  2, 29, 2,  0,  0, 0},
      {"nonleap 2/28",   2026,  2, 28, 6, 23, 59, 59,  2026,  3,  1, 7,  0,  0, 0},
  };

  int fails = 0;
  for (const ClockCase &c : cases) {
    tu::DT t;
    t.year = c.y;
    t.month = c.mo;
    t.day = c.d;
    t.weekday = c.wd;
    t.hour = c.h;
    t.minute = c.mi;
    t.second = c.s;

    tu::addOneSecond(t);

    const bool ok = (t.year == c.ey && t.month == c.emo && t.day == c.ed && t.weekday == c.ewd &&
                     t.hour == c.eh && t.minute == c.emi && t.second == c.es);
    if (!ok) ++fails;
    logLine("[clk-test] +1s  %-15s %s", c.name, ok ? "OK" : "FAIL");
  }

  // 月历那一侧：addDays 跨月跨年（退位）
  int wy = 2026, wm = 1, wd = 3;
  tu::addDays(wy, wm, wd, -7);
  const bool okBack = (wy == 2025 && wm == 12 && wd == 27);
  if (!okBack) ++fails;
  logLine("[clk-test] -7d  %-15s %s", "addDays back", okBack ? "OK" : "FAIL");

  logLine("[clk-test] result = %s (%d fail)", fails == 0 ? "OK" : "FAIL", fails);
}

// ---- 温湿度 ----
//
// 一次读数里有三个层次，日志全部打出来，因为「哪个才是对的」取决于校准：
//   1. rawTemp / rawHumi：寄存器原始 16 位，两段 CRC 都已校验；
//   2. tempC  ：数据手册公式 175*raw/65536 - 45；
//   3. tempAdjC：再叠加官方例程那个 -4 °C 补偿。
// 官方为什么减 4 我没有权威依据（i2c_equipment.cpp:98 的 SHTC3_PETP_VOL = 4），
// 所以两个值都印出来 —— 拿手持表一对就知道该采用哪个（§7 第 9 项）。
void sensorSelfTest() {
  if (!shtc3::ready()) {
    logLine("[shtc3] self-test skipped: sensor not ready");
    return;
  }
  logLine("[shtc3] id = 0x%04X", (unsigned)shtc3::sensorId());

  for (int i = 0; i < 3; ++i) {
    shtc3::Reading r;
    if (!shtc3::read(&r)) {
      logLine("[shtc3] sample %d: FAIL (i2c err=%d)", i + 1, i2cbus::lastError());
      continue;
    }
    logLine("[shtc3] sample %d: raw=%u/%u  t=%.2fC  t_adj=%.2fC  rh=%.1f%%", i + 1,
            (unsigned)r.rawTemp, (unsigned)r.rawHumi, r.tempC, r.tempAdjC, r.humi);
    delay(120);
  }

  // 字节序判定（§7 第 9 项）。
  //
  // 换用「湿度优先」的命令 0x58E0 再量一次，把芯片返回的两对原始值原样打出来
  // （不做任何解释）。如果 0x7866 是「先温度」、0x58E0 是「先湿度」，两组
  // 「第一对」就应该互换 —— 那说明命令字有效、解码没错，读数与体感不符只能
  // 是别的物理原因。两组一模一样则说明命令字被忽略、或根本不是这颗芯片。
  shtc3::Reading rh;
  if (shtc3::readRhFirst(&rh)) {
    logLine("[shtc3] cmd 0x58E0 (RH first): first=%u second=%u", (unsigned)rh.rawFirst,
            (unsigned)rh.rawSecond);
  } else {
    logLine("[shtc3] cmd 0x58E0: FAIL (i2c err=%d)", i2cbus::lastError());
  }

  // 芯片内部温度只作参照：它读的是 SoC 结温，恒定高于环境温度，
  // 但能回答「板子到底热不热」这个问题。
  logLine("[shtc3] ref: chip internal = %.1fC (not ambient)", (double)temperatureRead());
}

// 时区表自检：用几个固定的 UTC 时刻去问「这个时区当时偏移多少」。
//
// 为什么要开机跑一遍：DST 规则一旦写错，只有到换季那天才会暴露 —— 而那时
// 谁也想不到是这里的问题。这里把南北半球、跨年 DST、无 DST 三类都钉住。
// 检查完会把时区恢复成 cfg::kTimeZoneName，不影响后续逻辑。
void timeSelfTest() {
  struct Case {
    const char *zone;
    int64_t utc;
    int expectMin;
  };

  // 2026-07-15 12:00 UTC（北半球夏令时中 / 南半球冬令时中）
  const tu::DT jul = [] {
    tu::DT t;
    t.year = 2026;
    t.month = 7;
    t.day = 15;
    t.hour = 12;
    t.minute = 0;
    t.second = 0;
    return t;
  }();
  // 2026-01-15 12:00 UTC（反过来）
  tu::DT jan = jul;
  jan.month = 1;

  const int64_t julUtc = tu::toEpoch(jul);
  const int64_t janUtc = tu::toEpoch(jan);

  const Case cases[] = {
      {"UTC", julUtc, 0},
      {"Asia/Shanghai", julUtc, 480},
      {"Asia/Tokyo", janUtc, 540},
      {"Asia/Kolkata", julUtc, 330},
      {"Europe/London", janUtc, 0},
      {"Europe/London", julUtc, 60},
      {"Europe/Paris", janUtc, 60},
      {"Europe/Paris", julUtc, 120},
      {"America/New_York", janUtc, -300},
      {"America/New_York", julUtc, -240},
      {"America/Los_Angeles", julUtc, -420},
      {"America/Phoenix", julUtc, -420},  // 亚利桑那不实行 DST，全天候 -7
      {"Australia/Sydney", janUtc, 660},  // 南半球：一月在夏令时里
      {"Australia/Sydney", julUtc, 600},
      {"Pacific/Auckland", janUtc, 780},
      {"Pacific/Auckland", julUtc, 720},
  };

  int fail = 0;
  for (const Case &c : cases) {
    tz::setByName(c.zone);
    const int got = tz::offsetMinutesAt(c.utc);
    const bool ok = (got == c.expectMin);
    if (!ok) ++fail;
    logLine("[tz-test] %-20s %s  got=%+d min expect=%+d min", c.zone, ok ? "OK  " : "FAIL",
            got, c.expectMin);
  }

  // 往返：本地 DT -> UTC -> 本地 DT 必须回到原值
  tz::setByName(cfg::kTimeZoneName);
  tu::DT probe = jul;
  probe.month = 10;
  probe.day = 23;
  probe.hour = 14;
  probe.minute = 13;
  probe.second = 36;
  const tu::DT back = tz::toLocal(tz::toUtc(probe));
  const bool rtOk = back.year == probe.year && back.month == probe.month &&
                    back.day == probe.day && back.hour == probe.hour &&
                    back.minute == probe.minute && back.second == probe.second;
  if (!rtOk) ++fail;
  logLine("[tz-test] roundtrip %s  %04d-%02d-%02d %02d:%02d:%02d -> %04d-%02d-%02d %02d:%02d:%02d",
          rtOk ? "OK  " : "FAIL", probe.year, probe.month, probe.day, probe.hour, probe.minute,
          probe.second, back.year, back.month, back.day, back.hour, back.minute, back.second);

  // epoch <-> 日历 往返 + 星期（2026-10-23 是周五 = 5）
  tu::DT wd = probe;
  wd.weekday = 0;
  const tu::DT wdBack = tu::fromEpoch(tu::toEpoch(wd));
  const bool wdOk = (wdBack.weekday == 5) && (wdBack.year == wd.year) &&
                    (wdBack.month == wd.month) && (wdBack.day == wd.day);
  if (!wdOk) ++fail;
  logLine("[tz-test] weekday  %s  2026-10-23 -> wd=%d (expect 5 = Fri)", wdOk ? "OK  " : "FAIL",
          wdBack.weekday);

  logLine("[tz-test] result = %s (%d fail)", fail == 0 ? "OK" : "FAIL", fail);
}

// 采一次温湿度并写进界面状态。
//
// 失败时保留上一次的值，只在串口留痕 —— 屏幕上突然冒出「--.-」比显示一个
// 几十秒前的读数更糟，而这块屏是常驻桌面、要能一眼扫过去的。
bool readSensors(bool verbose) {
  if (!shtc3::ready()) {
    return false;
  }
  shtc3::Reading r;
  if (!shtc3::read(&r)) {
    if (verbose) {
      logLine("[shtc3] read failed (i2c err=%d)", i2cbus::lastError());
    }
    return false;
  }
  g_state.tempC = r.tempAdjC;
  g_state.humi = r.humi;
  g_sensorOk = true;
  g_dirty = true;
  if (verbose) {
    logLine("[shtc3] t=%.2fC rh=%.1f%% (raw %u/%u)", r.tempAdjC, r.humi, (unsigned)r.rawTemp,
            (unsigned)r.rawHumi);
  }
  return true;
}

// 采一次电池电压并写进界面状态。
//
// 与温湿度同样的取舍：读失败就保持上一次的百分比，不把图标打成空格 ——
// 「电量未知」和「电量为 0」在屏幕上长得一样，但那两件事差得远。
bool readBattery(bool verbose) {
  if (!battery::ready()) {
    return false;
  }
  battery::Sample s;
  if (!battery::read(&s)) {
    if (verbose) {
      logLine("[bat] read failed");
    }
    return false;
  }
  // 原始电压也留一份：宠物的动画档位按它分（ADR-0019 决定 9），
  // 而百分比是过了死区的显示值，两者不是一回事。
  g_packV = s.packV;
  // 电压分档（v0.2.3）：判定与轮询基线切换一起做，迟滞在函数内部。
  updatePowerTier(g_packV);
  // 显示值走死区（v0.1.2）：|新读数 - 当前显示值| 达到阈值才更新。
  //
  // 比较的是「新读数 vs 当前显示值」，不是「新读数 vs 上一次读数」——
  // 后者会让缓慢漂移一路累积，最后在某一帧连跳好几格。死区要卡住的是屏幕。
  //
  // 阈值按百分比定（config.h）：换折线之后，同样 2% 在中段只值约 13 mV、
  // 底部值约 48 mV。按毫伏设阈值，两个区间的效果会差近四倍。
  //
  // 首次读数（当前显示值 = -1）不进死区直接落值 —— 否则 '--%' 会赖在屏幕上
  // 直到电压变化跨过阈值，那说不通。
  const int shown = g_state.batteryPct;
  const int band = (shown >= 0 && shown <= cfg::kBatDeadbandLowMax) ? cfg::kBatDeadbandLowPct
                                                                   : cfg::kBatDeadbandPct;
  int delta = s.pct - shown;
  if (delta < 0) delta = -delta;
  const bool update = (shown < 0) || (delta >= band);
  if (update) {
    g_state.batteryPct = s.pct;
    g_dirty = true;  // 只有这一段会改 batteryPct，改了屏幕就一定得重画
  }
  // 串口永远打**原始估算值**；被死区挡下时再追加屏幕上的实际值。
  // 没有原始值，以后就查不出是死区阈值设错了还是曲线错了；
  // 没有 disp，就分不清「屏幕上写的是这个数」和「屏幕上还挂着旧数」。
  const int disp = update ? s.pct : shown;
  if (verbose) {
    if (disp == s.pct) {
      logLine("[bat] raw=%d pin=%dmV pack=%.3fV -> %d%%", s.raw, s.pinMv, (double)s.packV, s.pct);
    } else {
      logLine("[bat] raw=%d pin=%dmV pack=%.3fV -> %d%% (disp %d%%)", s.raw, s.pinMv, (double)s.packV,
              s.pct, disp);
    }
  }
  return true;
}

// 把 netwifi 的三态投影到界面状态；变了才置脏。
//
// 映射刻意只有一对三：Connected -> 满格、Connecting -> 半格、NotConfigured -> 叉。
// 没有「断开」这个独立显示态 —— 只要还在重连，屏幕上就该是半格。
bool syncWifiToState() {
  WifiState want = WIFI_CONNECTING;
  switch (netwifi::state()) {
    case netwifi::State::Connected:
      want = WIFI_ON;
      break;
    case netwifi::State::NotConfigured:
      want = WIFI_OFF;
      break;
    default:
      want = WIFI_CONNECTING;
      break;
  }
  if (g_state.wifi == want) {
    return false;
  }
  g_state.wifi = want;
  g_dirty = true;
  return true;
}

// 把快照投影到界面状态。返回是否变了（变了才置脏）。
//
// 变了的判定不能拿指针比，也不能每次都置脏 —— 面板二从 LPM 醒来重画一帧要
// 先切 HPM 再等 100 ms，为了一个没变的数字付这个代价不值。
bool syncServerToState() {
  bool changed = false;

  for (int i = 0; i < g_state.serverCount; ++i) {
    const snapshot::Data &d = snapshot::data(i);
    AppState::ServerState &sv = g_state.servers[i];

    // 新鲜度先算：只有**停更**时龄期才会画到屏上（页尾「离线 42 s」）。
    // 新鲜的时候必须把它钉成 0 —— 否则 ageSec 每秒 +1，这个函数就会每秒
    // 返回 true，面板二每秒从 LPM 醒一次（每次先切 HPM 再等 100 ms），
    // 省电等于完全没做。停更后按 5 秒一档，同理不为它付 1 Hz 的代价。
    const bool hasData = d.valid;
    const bool staleNow = snapshot::stale(i);
    // 页尾只在「停更」或「断网」时才把龄期显示出来，所以也只在那个时候让它跳动。
    // 断网要单独算：WiFi 刚掉时数据可能还没到停更阈值，那时候屏上仍然
    // 应该立刻出现「离线」，而不是等龄期爬过阈值才提示。
    const bool showAge = hasData && (staleNow || g_state.wifi != WIFI_ON);
    const uint32_t ageSec = showAge ? (snapshot::ageMs(i) / 5000u) * 5u : 0;
    if (sv.hasData != hasData || sv.stale != staleNow || sv.ageSec != ageSec) {
      sv.hasData = hasData;
      sv.stale = staleNow;
      sv.ageSec = ageSec;
      changed = true;

      // 把页尾那句话原样打进串口。A2 的「断网/停更时页尾出现龄期」是视觉断言，
      // 没有这行日志就只能靠肉眼看屏 —— 而肉眼看屏没法进自动化、也没法回放。
      // 日志一律 ASCII（仓库约定），所以这里打的是与屏上一一对应的标签，
      // 不是屏上那句中文原文。原因不只是风格：Serial 用 setTxTimeoutMs(0)
      // 之后缓冲区满会**丢字节**，而一个丢字节的 UTF-8 汉字会变成乱码，
      // 读日志的人会以为设备在输出垃圾。ASCII 丢一个字节顶多糊一个字符。
      const char *tag = !sv.hasData ? "no-data"
                        : (g_state.wifi != WIFI_ON) ? "offline"
                        : sv.stale                  ? "stale"
                                                   : "ok";
      static char lastTag[cfg::kMaxServers][16] = {};
      if (strcmp(tag, lastTag[i]) != 0) {
        logLine("[ui] footer srv=%d: %s", i, tag);
        snprintf(lastTag[i], sizeof(lastTag[i]), "%s", tag);
      }
    }

    if (!hasData) {
      continue;
    }

    uint8_t mask = 0;
    if (d.hasCpu) {
      mask |= AppState::KN_CPU;
      if (sv.cpuPct != d.cpuPct) {
        sv.cpuPct = d.cpuPct;
        changed = true;
      }
    }
    if (d.hasMem) {
      mask |= AppState::KN_MEM;
      if (sv.memPct != d.memPct || strcmp(sv.memDetail, d.memDetail) != 0) {
        sv.memPct = d.memPct;
        snprintf(sv.memDetail, sizeof(sv.memDetail), "%s", d.memDetail);
        changed = true;
      }
    }
    if (d.hasDisk) {
      mask |= AppState::KN_DISK;
      if (sv.diskPct != d.diskPct || strcmp(sv.diskDetail, d.diskDetail) != 0) {
        sv.diskPct = d.diskPct;
        snprintf(sv.diskDetail, sizeof(sv.diskDetail), "%s", d.diskDetail);
        changed = true;
      }
    }
    if (d.hasLoad) {
      mask |= AppState::KN_LOAD;
      if (sv.load1 != d.load1) {
        sv.load1 = d.load1;
        changed = true;
      }
    }
    if (d.hasCert) {
      mask |= AppState::KN_CERT;
      if (sv.certDays != d.certDays) {
        sv.certDays = d.certDays;
        changed = true;
      }
    }
    if (sv.known != mask) {
      sv.known = mask;
      changed = true;
    }

    const snapshot::Probe probes[6] = {d.svcWeb,  d.svcSelect, d.svcWb,
                                      d.svcApi,  d.svcUpload, d.svcMa12};
    for (int j = 0; j < 6; ++j) {
      ProbeState want = PROBE_UNKNOWN;
      if (probes[j] == snapshot::Probe::Ok) {
        want = PROBE_OK;
      } else if (probes[j] == snapshot::Probe::Fail) {
        want = PROBE_FAIL;
      }
      if (sv.probes[j].state != want) {
        sv.probes[j].state = want;
        changed = true;
      }
    }
  }

  return changed;
}

// 自发热诊断：停掉一切重绘，静置 kThermalProbeMs，定期记录两种温度。
//
// 为什么要做这件事：SHTC3 读到 35 °C，而 SoC 结温 36 °C 也跟着走 —— 两者贴得
// 太近，无法判断「这块板本来就 35 °C」还是「我们自己刷屏把它烘热了」。重绘
// 只在面板一发生，1 秒一帧、每帧约 15 ms，理论上只有 1.5% 占空比，但不该靠
// 推测，静置一百八十秒看温度走哪去，比讨论有用。
void runThermalProbe() {
  logLine("[therm] probe start: %lus, no redraw, cpu=%uMHz",
          (unsigned long)(cfg::kThermalProbeMs / 1000), (unsigned)getCpuFrequencyMhz());
  const uint32_t t0 = millis();
  uint32_t next = t0 + cfg::kThermalProbePeriodMs;
  unsigned n = 0;
  while (millis() - t0 < cfg::kThermalProbeMs) {
    if ((int32_t)(millis() - next) >= 0) {
      next += cfg::kThermalProbePeriodMs;
      shtc3::Reading r;
      const bool ok = shtc3::read(&r);
      logLine("[therm] t+%3lus chip=%5.1fC shtc3=%s%.2fC rh=%.1f%%",
              (unsigned long)((millis() - t0) / 1000), (double)temperatureRead(),
              ok ? "" : "FAIL ", ok ? r.tempC : 0.0f, ok ? r.humi : 0.0f);
      ++n;
    }
    delay(50);
  }
  logLine("[therm] probe done, %u samples", n);
}

// 把 todo::Data 投影到 AppState。返回 true 表示真有东西变了，需要重画。
//
// 相对到期串（「逾期6天」/「明天」/「11-05」）在这里换算，因为它依赖当前时间，
// 而 todo 模块只负责取数、不知道屏幕上的钟走到哪儿。换算结果按输入签名缓存
// （issue #25）：数据/日期不变时复用上一轮结果，变了才重算；缓存结果与旧值
// 之间的比较用 strcmp：每分钟最多变一次，不会把面板一从 LPM 里一秒一拽。
bool syncTodoToState() {
  const todo::Data &d = todo::data();
  bool changed = false;

  const bool hasData = d.valid;
  const bool staleNow = todo::stale();
  if (g_state.todoHasData != hasData || g_state.todoStale != staleNow ||
      g_state.todoPending != d.pending || g_state.todoOverdue != d.overdue ||
      g_state.todoUpgrade != d.upgradeRequired ||
      g_state.todoKeyRejected != d.keyRejected ||
      g_state.todoEndpointMissing != d.endpointMissing) {
    g_state.todoHasData = hasData;
    g_state.todoStale = staleNow;
    g_state.todoPending = d.pending;
    g_state.todoOverdue = d.overdue;
    g_state.todoUpgrade = d.upgradeRequired;
    g_state.todoKeyRejected = d.keyRejected;
    g_state.todoEndpointMissing = d.endpointMissing;
    changed = true;
  }

  // 槽位正文 + 相对到期。到期串格式非法时只清掉这一行的到期，正文照常显示，
  // 并把这一行计进 todoBad —— A3 要求「只跳过这一条、其余五条照常」。
  // 「今天」优先用服务端下发的 today：设备时钟被时区、SNTP 抖动带偏时，
  // 用它算出来的天数才是用户看到的那个「今天」（v0.1.4 流程文档铁律二）。
  //
  // 相对到期换算缓存（issue #25）：稳态 loop 按 5 ms 节拍（≈200 Hz）每轮都进本
  // 函数，旧代码对 6 槽逐个跑 relativeDue()（每槽 2 次 sscanf + 2 次
  // daysFromCivil + 1 次 snprintf），待办数据与日期不变时这些重算全部是白做。
  // 缓存状态在匿名命名空间：签名 = 数据版本（valid/pollCount/fetchedMs/badRows）、
  // 服务端 today、本机年月日、各槽 due[] 原文；签名未变直接复用上一轮的 rel[]
  // 与坏行计数，签名变化才重算。badRows 与 strcmp 置脏语义不变。
  bool sigChanged = d.valid != g_todoCachedValid || d.pollCount != g_todoCachedPollCount ||
                    d.fetchedMs != g_todoCachedFetchedMs || d.badRows != g_todoCachedBadRowsBase ||
                    strcmp(d.today, g_todoCachedToday) != 0 || g_state.year != g_todoCachedYear ||
                    g_state.month != g_todoCachedMonth || g_state.day != g_todoCachedDay;
  if (!sigChanged) {
    for (int i = 0; i < cfg::kTodoSlots; ++i) {
      if (strcmp(d.due[i], g_todoCachedDue[i]) != 0) {
        sigChanged = true;
        break;
      }
    }
  }

  if (sigChanged) {
    g_todoCachedValid = d.valid;
    g_todoCachedPollCount = d.pollCount;
    g_todoCachedFetchedMs = d.fetchedMs;
    g_todoCachedBadRowsBase = d.badRows;
    snprintf(g_todoCachedToday, sizeof(g_todoCachedToday), "%s", d.today);
    g_todoCachedYear = g_state.year;
    g_todoCachedMonth = g_state.month;
    g_todoCachedDay = g_state.day;
    int recomputedBadRows = d.badRows;
    for (int i = 0; i < cfg::kTodoSlots; ++i) {
      snprintf(g_todoCachedDue[i], sizeof(g_todoCachedDue[i]), "%s", d.due[i]);
      g_todoRelCache[i][0] = '\0';
      if (d.due[i][0] != '\0') {
        char rel[16] = {};
        if (!todo::relativeDue(d.due[i], d.today, g_state.year, g_state.month, g_state.day,
                               rel, sizeof(rel))) {
          ++recomputedBadRows;
        } else {
          snprintf(g_todoRelCache[i], sizeof(g_todoRelCache[i]), "%s", rel);
        }
      }
    }
    g_todoCachedBadRows = recomputedBadRows;
  }

  int badRows = g_todoCachedBadRows;
  for (int i = 0; i < cfg::kTodoSlots; ++i) {
    if (strcmp(g_state.todos[i].text, d.text[i]) != 0 ||
        strcmp(g_state.todos[i].due, g_todoRelCache[i]) != 0) {
      snprintf(g_state.todos[i].text, sizeof(g_state.todos[i].text), "%s", d.text[i]);
      // 到期串用定长 memcpy：缓存是二维字符数组，GCC 对子下标数组做 %s / strncpy
      // 长度推断会误报截断警告（与 d.text[i] 这类结构成员不同）；memcpy 不做字符串
      // 长度分析，拷贝长度留 1 字节余量，末尾强制补 NUL。
      memcpy(g_state.todos[i].due, g_todoRelCache[i], sizeof(g_state.todos[i].due) - 1);
      g_state.todos[i].due[sizeof(g_state.todos[i].due) - 1] = '\0';
      changed = true;
    }
  }
  const bool badNow = hasData && (badRows > 0);
  if (g_state.todoBad != badNow) {
    g_state.todoBad = badNow;
    changed = true;
    logLine("[todo] %d bad row(s) - those rows keep their text but drop the due", badRows);
  }

  // 行程点：tripsMonth 是「这份 days 属于哪个月」，月份对不上就一个点都不标
  // （防止 11 月 1 日还按 10 月的 days 在 11 月的格子上点出点来）。
  int monthKey = 0;
  if (d.tripsMonth[0] != '\0') {
    int y = 0, m = 0;
    if (sscanf(d.tripsMonth, "%d-%d", &y, &m) == 2) {
      monthKey = y * 100 + m;
    }
  }
  if (g_state.tripMonthKey != monthKey) {
    g_state.tripMonthKey = monthKey;
    changed = true;
  }
  if (memcmp(g_state.tripCount, d.tripCount, sizeof(g_state.tripCount)) != 0) {
    memcpy(g_state.tripCount, d.tripCount, sizeof(g_state.tripCount));
    changed = true;
  }

  // 页尾那句话也打进串口，理由与 serverFooterNote 相同：视觉断言要有取证手段。
  // 同样是 ASCII 标签而不是屏上那句中文，理由见上面 server 那段。
  // 「+N」的触发条件与 ui.cpp 的 todoNote 必须一致：页首数 > 屏上行数，
  // 不是 > 6 —— 服务端只给 5 条而 pending=6 时，页尾也要能挂 +1。
  const bool plusN = g_state.todoPending > d.slots;
  const char *tag = g_state.todoKeyRejected        ? "key-rejected"
                    : g_state.todoEndpointMissing  ? "endpoint-missing"
                    : g_state.todoUpgrade          ? "upgrade"
                    : !g_state.todoHasData         ? "no-data"
                    : g_state.todoBad              ? "bad-rows"
                    : g_state.todoStale            ? "stale"
                    : plusN                        ? "plus-n"
                                                   : "ok";
  static char lastTag[24] = {};
  static int lastPending = -1;
  if (strcmp(tag, lastTag) != 0 || g_state.todoPending != lastPending) {
    logLine("[ui] footer todo: %s (pending=%d rows=%d overdue=%d)", tag,
            g_state.todoPending, d.slots, g_state.todoOverdue);
    snprintf(lastTag, sizeof(lastTag), "%s", tag);
    lastPending = g_state.todoPending;
  }

  return changed;
}

void fillFakeData() {
  g_state.panel = 0;
  g_state.year = 2026;
  g_state.month = 10;
  g_state.day = 22;
  g_state.weekday = 4;  // 周四
  g_state.hour = 10;
  g_state.minute = 22;
  g_state.second = 31;

  // 以这份假数据为基准启动工作时钟。M2 换成 RTC 读回的真实时间即可，
  // 进位规则与刷新节奏都不用动。
  tu::DT t;
  t.year = g_state.year;
  t.month = g_state.month;
  t.day = g_state.day;
  t.weekday = g_state.weekday;
  t.hour = g_state.hour;
  t.minute = g_state.minute;
  t.second = g_state.second;
  workclock::begin(t);
  g_state.tempC = 24.5f;
  g_state.humi = 48.0f;
  // 温湿度先给一组占位值，shtc3 第一次读数成功就被覆盖。
  // 传感器读不到时屏幕上就是这组数，串口会有 [shtc3] MISSING 或 read failed。
  //
  // 电量不给占位值（v0.1.2）：v0.1.1 及以前这里是 87，于是 ADC 读不到时
  // 屏幕会真诚地报 87% —— 一个编出来的数。现在留 -1，页首画 "--%"。
  g_state.wifi = WIFI_CONNECTING;
  // 自检假数据（v0.1.4）：口径照真契约走 —— 页首是 pending（全量未完成），
  // 到期串是「逾期N天 / 今天 / 明天 / N天后 / MM-DD」五档，
  // 行程点是 tripping 的当月天号。这组数只在这块板的 --selftest 分支用。
  g_state.todoPending = 6;
  g_state.todoOverdue = 4;

  const char *texts[cfg::kTodoSlots] = {"交周报", "买牛奶", "缴水电费", "换滤芯", "取快递", "整理照片"};
  const char *dues[cfg::kTodoSlots] = {"逾期1天", "明天", "逾期3天", "4天后", "今天", "11-05"};
  for (int i = 0; i < cfg::kTodoSlots; ++i) {
    snprintf(g_state.todos[i].text, sizeof(g_state.todos[i].text), "%s", texts[i]);
    snprintf(g_state.todos[i].due, sizeof(g_state.todos[i].due), "%s", dues[i]);
  }

  g_state.tripMonthKey = 202610;
  memset(g_state.tripCount, 0, sizeof(g_state.tripCount));
  g_state.tripCount[12] = 1;
  g_state.tripCount[22] = 2;
  g_state.tripCount[24] = 2;
  g_state.tripCount[27] = 3;
  g_state.tripCount[30] = 1;

  // 面板二在拿到第一份快照前是「还不知道」，不是「全是 0」也不是「全是叉」。
  // 所以这里只摆好六行的标签，状态统一 Unknown，known 位一个都不置。
  g_state.serverCount = cfg::kServerCount;
  g_state.serverPage = 0;
  for (int i = 0; i < g_state.serverCount; ++i) {
    AppState::ServerState &sv = g_state.servers[i];
    sv.alias = cfg::kServerAlias[i];
    sv.probeCount = 6;
    // 右栏六行只显示脱敏别名（issue #48）：真实探针目标在 secrets.h，不上屏、不进日志。
    sv.probes[0] = {cfg::kLabelWeb, PROBE_UNKNOWN};
    sv.probes[1] = {cfg::kLabelSelect, PROBE_UNKNOWN};
    sv.probes[2] = {cfg::kLabelWb, PROBE_UNKNOWN};
    sv.probes[3] = {cfg::kLabelApi, PROBE_UNKNOWN};
    sv.probes[4] = {cfg::kLabelUpload, PROBE_UNKNOWN};
    sv.probes[5] = {cfg::kLabelMa12, PROBE_UNKNOWN};
    sv.known = 0;
    sv.hasData = false;
    sv.stale = false;
    sv.ageSec = 0;
  }
}

// 需要省电时先切 HPM 再写，写完按空闲计时切回 LPM。
void paint() {
  U8G2 *g = g_lcd.g();
  if (g == nullptr) {
    return;
  }
  // 鹅的姿态在这里定格：一帧只取一次时间，ui 拿到的是快照而不是取值函数。
  // （若让 ui 自己调 pet::sample()，一帧里两次取 millis 跨过秒边界时，
  //   头和脚会各自站在不同的姿态上。）
  g_state.petView = pet::sample(millis());
  const bool showHeaderTime = (g_state.panel != 0);  // 面板一隐藏页首时间（ADR-0002）
  if (g_state.about) {
    ui::drawAbout(g, g_state);
  } else {
    ui::drawFrame(g, g_state, showHeaderTime);
  }
  if (g_bootHintUntil != 0 && (int32_t)(millis() - g_bootHintUntil) < 0) {
    ui::drawToast(g, "预留");
  }
  if (g_contrastHintUntil != 0 && (int32_t)(millis() - g_contrastHintUntil) < 0) {
    ui::drawContrastHint(g, settings::indexOf(0), cfg::kContrastCount);
  }
  const uint32_t t0 = micros();
  g_lcd.refreshAll();
  const uint32_t flushUs = micros() - t0;
  if (g_logNextPaint) {
    // 按键触发的那一帧单独打一行：没有这行，「按键有效但屏没变」和
    // 「按键根本没进来」在串口上长得一模一样。
    g_logNextPaint = false;
    logLine("[paint] panel=%d about=%d lpm=%d flush=%luus", g_state.panel, g_state.about ? 1 : 0,
            g_lpm ? 1 : 0, (unsigned long)flushUs);
  }
  g_dirty = false;
}

// 「活动」只由按键产生。重绘本身不算活动，否则秒针每秒重绘一次，
// 空闲计时永远回不到 0，就再也进不了 LPM 了。
//
// v0.2.0：它同时是「夜间档内任意按键 = 临时解除降级 60 秒」的唯一入口
// （ADR-0026 §8）。放这里而不是 handleKey/handleBoot 末尾，是因为两个入口的
// 第一句都是 noteActivity()，而夜间档的呈现吸收规则（见 loop 里的
// `if (g_night && !g_minuteTickNow) g_dirty = false;`）会吃掉「按了键但没到
// 分钟跳」的那一帧 —— 只有在这里**先把 g_night 翻成 false**，那一帧才画得出来。
void noteActivity() {
  g_lastActivityMs = millis();
  if (g_night) {
    g_nightWakeUntil = millis() + cfg::kNightWakeHoldMs;
    g_night = false;
    g_state.nightMode = false;
    setPollBase(false, g_eco);  // 宽限期内按白天节奏轮询（省电档仍生效）
    logLine("[night] key wake, normal %u s", (unsigned)(cfg::kNightWakeHoldMs / 1000));
  }
}

// 对比度改由 settings 注册表持有（v0.1.1，docs/adr/0017）：面板上的 BOOT
// 长按热键与关于页设置版面里的「切换选中行选项」改的是同一个值、写同一份 NVS。
// 这里只保留热键路径自己那一份 toast —— 注册表刻意不弹 toast，
// 因为设置版面里整行反显就是反馈，toast 会把它盖住。
void cycleContrast() {
  const uint8_t idx = settings::indexOf(0);
  const uint8_t next = (uint8_t)((idx + 1) % cfg::kContrastCount);
  settings::indexRef(0) = next;
  g_lcd.setContrast(cfg::kContrastLevels[next]);
  settings::save(0);  // 变更即写：重启后必须还在这一档
  g_contrastHintUntil = millis() + cfg::kContrastHintMs;
  logLine("[key] contrast -> level %u/%u (%u)", (unsigned)(next + 1),
          (unsigned)cfg::kContrastCount, (unsigned)cfg::kContrastLevels[next]);
  g_dirty = true;
}

void goHome() {
  // 回主页同时关掉关于页与设置版面 —— 设置版面是覆盖层的一部分，
  // 不该在「回主页」之后还留在屏上（它没有独立的面板位）。
  g_state.about = false;
  g_state.aboutSettings = false;
  g_state.panel = 0;
  g_state.serverPage = 0;
  logLine("[key] go home (panel=0, about closed)");
  g_dirty = true;
}

void handleKey(Gesture gs) {
  if (gs == Gesture::None) {
    return;
  }
  noteActivity();
  switch (gs) {
    case Gesture::Short:
      if (g_state.about) {
        // 退出关于页时下半区重置回教程版面（A5 断言 2）：设置版面不记住
        // 上次停留位置。用户每次进关于页都先看到说明书，再按一次 BOOT 进设置。
        g_state.about = false;
        g_state.aboutSettings = false;
        logLine("[key] close about");
      } else if (g_state.panel == 0) {
        // 本地 → 服务器第 1 台；进服务器总是从第 1 台开始。
        g_state.panel = 1;
        g_state.serverPage = 0;
        logLine("[key] panel -> 1 srv=%d", g_state.serverPage);
      } else if (g_state.serverPage < g_state.serverCount - 1) {
        // 服务器页内翻页：主机A(1/N) → … → 主机N(N/N)。
        ++g_state.serverPage;
        logLine("[key] server page -> %d/%d", g_state.serverPage + 1, g_state.serverCount);
      } else {
        // 最后一台 → 回到本地。
        g_state.panel = 0;
        g_state.serverPage = 0;
        logLine("[key] panel -> 0");
      }
      break;
    case Gesture::Long:
      goHome();
      break;
    case Gesture::Double:
      // KEY 双击在关于页两版内语义相同（v0.1.1，docs/adr/0017 Q9-c）：
      // 关于页已开着就回到它的默认视图 —— 教程版面。这是设置版面的
      // 对称返回，用户不会被困在设置版面里。
      if (g_state.about && g_state.aboutSettings) {
        g_state.aboutSettings = false;
        logLine("[key] settings -> tutorial pane");
      } else {
        g_state.about = !g_state.about;
        logLine("[key] about -> %d", (int)g_state.about);
      }
      break;
    default:
      break;
  }
  g_logNextPaint = true;
  g_dirty = true;
}

void handleBoot(Gesture gs) {
  if (gs == Gesture::None) {
    return;
  }
  noteActivity();
  // BOOT 的语义随位置变化（v0.1.1，docs/adr/0017 的手势矩阵）：
  //   面板上        短按 = 立即拉数据重绘；长按 = 循环对比度热键；双击 = 预留
  //   关于页教程版面 短按 = 进设置版面；      长按 = 进设置版面；  双击 = 预留
  //   关于页设置版面 短按 = 选中行下一行；    长按 = 切换选中行选项；双击 = 预留
  // 教程版面把长按也绑成「进设置版面」是刻意的：旧固件的肌肉记忆是
  // 「BOOT 长按调对比度」，让它直接进设置版面，等于再长按一次就切到对比度，
  // 旧习惯两拍内仍然有效。
  const bool settingsPane = g_state.about && g_state.aboutSettings;
  const bool aboutPane = g_state.about && !g_state.aboutSettings;
  switch (gs) {
    case Gesture::Short:
      if (settingsPane) {
        settings::selectNext();
        logLine("[boot] settings select -> row %u/%u", (unsigned)(settings::selected() + 1),
                (unsigned)settings::count());
      } else if (aboutPane) {
        g_state.aboutSettings = true;
        logLine("[boot] about -> settings pane");
      } else {
        // 文档里这一格写的是「立即拉数据并重绘」，所以它必须真的去拉 ——
        // 只置脏的话，改了服务器上的源文件还得等下一个 5 分钟轮询，
        // 而「按一下就同步」正是 A3 用来验证契约的那一下。
        logLine("[boot] force refresh: snapshot + todo");
        snapshot::requestRefresh();
        todo::requestRefresh();
        // 鹅抬头 1.5 s（v0.1.3，docs/adr/0019 决定 10）：这是这次拉取的副产品 ——
        // 等待时是「我等着」，数据到了是「我看到了」，同一个动作两种含义。
        // 零新手势、零新状态：不碰 ADR-0011 留给语音/AI 的那个预留槽。
        pet::seen(millis());
      }
      g_dirty = true;
      break;
    case Gesture::Long:
      if (settingsPane) {
        // 切换选中行的选项。串口打的是 ASCII 标签 + 档位，不打中文
        // （策划案 §5 M2：串口日志一律 ASCII）。
        const uint8_t idx = settings::cycleCurrent();
        logLine("[boot] settings cycle -> row %u option %u", (unsigned)(settings::selected() + 1),
                (unsigned)(idx + 1));
        // v0.1.5：切到声音三项时试听一声（用户拍板 Q4-A / Q5-A）。
        // 试听**不受声音总闸约束** —— 它是按键反馈，不是被总开关管辖的
        // 整点提示音。总开关关着时切这两项却毫无反应，会被当成按键失灵。
        previewSoundSetting();
      } else if (aboutPane) {
        g_state.aboutSettings = true;
        logLine("[boot] about -> settings pane (long)");
      } else {
        cycleContrast();
      }
      g_dirty = true;
      break;
    case Gesture::Double:
      // 「预留」而不是「按了没反应」——ADR-0003 的规矩：六个槽全部有归属。
      g_bootHintUntil = millis() + cfg::kContrastHintMs;
      logLine("[boot] reserved slot, not bound");
      g_dirty = true;
      break;
    default:
      break;
  }
}

// 字宽自检：把策划案 §4.3 里那几个「实测值」在**真机上**再量一遍。
// 离线那把尺子是我自己照着 u8g2_font.c 重写的解析器；这里用的是 u8g2 自己的
// getUTF8Width()，同一串文字两边算出同一个数，才说明离线量出来的版面能信。
// 期望值全部来自 docs/策划案.md §4.3（以及 ADR-0016 的字体表）。
void fontSelfTest() {
  U8G2 *g = g_lcd.g();
  if (g == nullptr) {
    return;
  }
  struct Case {
    const uint8_t *font;
    const char *text;
    int expect;
    const char *name;
  };
  // 中文用转义写，避免源文件编码在别处被转换后和字库对不上。
  static const char kWeek[] = "\xE4\xB8\x80\xE4\xBA\x8C\xE4\xB8\x89\xE5\x9B\x9B\xE4\xBA\x94\xE5\x85\xAD\xE6\x97\xA5";
  static const char kTodo[] = "\xE5\xBE\x85\xE5\x8A\x9E";
  const Case cases[] = {
      {ui::fontBig(), "10:22", 177, "logi58 10:22"},
      {u8g2_font_logisoso62_tn, "10:22", 192, "logi62 10:22(=inner)"},
      {u8g2_font_logisoso62_tn, "00:00:02", 286, "logi62 HH:MM:SS"},
      {ui::fontSec(), "02", 28, "logi20 02"},
      {ui::fontSec(), "31", 26, "logi20 31"},
      {ui::fontMid(), "24.5\xC2\xB0" "C", 103, "logi32 24.5C"},
      {ui::fontMid(), "-12.3\xC2\xB0" "C", 125, "logi32 -12.3C"},
      {ui::fontMid(), "48%", 60, "logi32 48%"},
      {ui::fontCn(), kWeek, 81, "wqy12 weekday"},
      {ui::fontCn(), kTodo, 23, "wqy12 todo"},
  };
  int fail = 0;
  for (const Case &c : cases) {
    g->setFont(c.font);
    const int w = (int)g->getUTF8Width(c.text);
    const bool ok = (w == c.expect);
    if (!ok) {
      ++fail;
    }
    logLine("[font-test] %-16s got=%3d expect=%3d %s", c.name, w, c.expect, ok ? "OK" : "MISMATCH");
  }
  logLine("[font-test] result = %s (%d fail)", fail == 0 ? "OK" : "FAIL", fail);

  // 候选表：左栏内宽只有 192 px，时间这一行到底能放多大，只能上板量。
  // 离线那把尺子（自己照 u8g2_font.c 重写的解析器）在 ASCII 上系统性偏小，
  // CJK 却是准的 —— 所以这组数字必须由设备自己给。
  const struct {
    const uint8_t *font;
    const char *tag;
  } clockFonts[] = {
      {u8g2_font_logisoso62_tn, "logi62"},
      {u8g2_font_logisoso58_tn, "logi58"},
      {u8g2_font_logisoso54_tn, "logi54"},
      {u8g2_font_logisoso50_tn, "logi50"},
      {u8g2_font_logisoso46_tn, "logi46"},
  };
  for (const auto &c : clockFonts) {
    g->setFont(c.font);
    const int wHm = (int)g->getUTF8Width("10:22");
    const int wS = (int)g->getUTF8Width("31");
    logLine("[font-cand] %s HH:MM=%3d sec20=%3d (inner=192)", c.tag, wHm, wS);
  }
}

// 上一次复位的原因。板子会自己重启的时候，这一行是唯一不用抓崩溃现场就能
// 分辨「软件崩了 / 电源掉压 / 看门狗」的证据 —— 崩溃栈走的是 UART0，
// 插着 USB 只看 COM6 是看不到的。
const char *resetReasonName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON:  return "poweron";
    case ESP_RST_EXT:      return "external";
    case ESP_RST_SW:       return "software";
    case ESP_RST_PANIC:    return "panic";
    case ESP_RST_INT_WDT:  return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT:      return "wdt";
    case ESP_RST_DEEPSLEEP:return "deepsleep";
    case ESP_RST_BROWNOUT: return "BROWNOUT";
    case ESP_RST_SDIO:     return "sdio";
    default:               return "unknown";
  }
}

void printBootReport() {
  Serial.println();
  Serial.println("========================================");
  Serial.printf("project : rlcd-workbench %s (%s)\n", ver::kVersion, ver::kDate);
  Serial.println("stage   : M5 boot (i2c + shtc3 + battery + wifi + server + todo + settings)");
  Serial.printf("uptime  : %lu s since boot\n", (unsigned long)(millis() / 1000));
  Serial.println("----------------------------------------");
  Serial.printf("reset   : %s\n", resetReasonName(esp_reset_reason()));
  Serial.printf("chip    : %s rev %d\n", ESP.getChipModel(), (int)ESP.getChipRevision());
  Serial.printf("cores   : %d @ %d MHz\n", (int)ESP.getChipCores(), (int)getCpuFrequencyMhz());
  Serial.printf("sdk     : %s\n", ESP.getSdkVersion());
  Serial.printf("flash   : %lu KB total\n", (unsigned long)(ESP.getFlashChipSize() / 1024));
  Serial.printf("heap    : %lu KB free / %lu KB total\n",
                (unsigned long)(ESP.getFreeHeap() / 1024),
                (unsigned long)(ESP.getHeapSize() / 1024));
  Serial.printf("psram   : %lu bytes\n", (unsigned long)ESP.getPsramSize());
  U8G2 *g = g_lcd.g();
  Serial.printf("canvas  : %ux%u\n", g ? (unsigned)g->getDisplayWidth() : 0U,
                g ? (unsigned)g->getDisplayHeight() : 0U);
  Serial.printf("i2c     : sda=%d scl=%d @%lu Hz, %s\n", cfg::kI2cSda, cfg::kI2cScl,
                (unsigned long)cfg::kI2cClockHz, i2cbus::ready() ? "up" : "DOWN");
  Serial.printf("shtc3   : %s, id=0x%04X\n", shtc3::ready() ? "ready" : "MISSING",
                (unsigned)shtc3::sensorId());
  // 还没有读数时不能报一个百分比：开机报告说的必须是测到的东西。
  if (g_state.batteryPct < 0) {
    Serial.printf("battery : %s, no reading yet\n", battery::ready() ? "ready" : "MISSING");
  } else {
    Serial.printf("battery : %s, %d%%\n", battery::ready() ? "ready" : "MISSING",
                  g_state.batteryPct);
  }
  Serial.printf("wifi    : %s, ssid=%s\n", netwifi::stateName(), netwifi::ssid());
  Serial.printf("time    : source=%s, rtc=%s, synced=%s\n", timesync::sourceName(),
                timesync::rtcPresent() ? "present" : "MISSING",
                timesync::synced() ? "yes" : "no");
  Serial.printf("clock   : %04d-%02d-%02d %02d:%02d:%02d wd=%d\n", g_state.year, g_state.month,
                g_state.day, g_state.hour, g_state.minute, g_state.second, g_state.weekday);
  // 来源标注是 A5 断言 3/4 的唯一串口证据：这一档到底是 NVS 读回来的、
  // 还是默认档、还是 NVS 越界回退的。少了 src=，「重启后档位还在吗」
  // 这个问题在串口上答不了。
  Serial.printf("contrast: level %u/%u (%u) src=%s\n", (unsigned)(settings::indexOf(0) + 1),
                (unsigned)cfg::kContrastCount, (unsigned)cfg::kContrastLevels[settings::indexOf(0)],
                settings::srcNameOf(0));
  Serial.println("========================================");
}

// 设置读回 + 生效。必须在 g_lcd.begin() 之后调（apply 要能真的设对比度），
// 在 printBootReport() 之前调（开机报告要打出 src=）。
//
// 三态（v0.1.1，docs/adr/0017 Q21）：
//   无 key（v0.1.0 升级后第一次开机）→ 静默用默认档，不打警告
//   有 key 但越界                  → 打一行 out of range 并回默认档
//   合法                           → 直接用
// 「越界回默认档」而不是「夹到最近合法档」：夹取会静默给出一个用户没选过的值。
void loadSettingsFromNvs() {
  cfg_g_lcd_setContrast = [](uint8_t level) { g_lcd.setContrast(level); };
  settings::loadAll();
  for (size_t i = 0; i < settings::count(); ++i) {
    if (settings::srcOf(i) == settings::Src::NvsOutOfRange) {
      logLine("[settings] %s: nvs value out of range -> default (level %u/%u)",
              settings::table()[i].nvsKey != nullptr ? settings::table()[i].nvsKey : "?",
              (unsigned)(settings::indexOf(i) + 1), (unsigned)settings::table()[i].optionCount);
    }
  }
  logLine("[settings] contrast level %u/%u src=%s", (unsigned)(settings::indexOf(0) + 1),
          (unsigned)cfg::kContrastCount, settings::srcNameOf(0));

  // 声音三项回读（v0.1.5）。打的是 key=on/off，不是中文 —— 串口一律 ASCII。
  const size_t si = settings::indexOfNvsKey("sound");
  const size_t ci = settings::indexOfNvsKey("chime");
  const size_t qi = settings::indexOfNvsKey("quiet");
  if (si < settings::count() && ci < settings::count() && qi < settings::count()) {
    logLine("[settings] sound=%s chime=%s quiet=%s (quiet %02u:00-%02u:00)",
            cfg_g_sound_master() ? "on" : "off", cfg_g_sound_chime() ? "on" : "off",
            cfg_g_sound_quiet() ? "on" : "off", (unsigned)cfg::kQuietStartHour,
            (unsigned)cfg::kQuietEndHour);
  }

  // 音量档位（v0.1.5 后续，docs/adr/0023；v0.1.6 起按 dB 报，docs/adr/0024）。
  //
  // 「volume」是全新的 NVS key，老固件从没写过，所以升级后第一次开机必然
  // src=Default。默认档（索引 3 = 0 dB）恰好等于 v0.1.5 一直在用的听感 ——
  // 升级不会让声音突变。但这件事只写在代码注释里没人看得见，所以在串口打一行：
  // 用户听到的音量和以为的不一样时，第一反应是「固件把我的设置吃了」，
  // 这一行就是答案。
  const size_t vi = settings::indexOfNvsKey("volume");
  if (vi < settings::count()) {
    const uint8_t vidx = settings::indexOf(vi);
    logLine("[settings] volume %u/%u (%d dB) src=%s", (unsigned)(vidx + 1),
            (unsigned)cfg::kVolumeCount, cfg::kVolumeDb[vidx], settings::srcNameOf(vi));
    if (settings::srcOf(vi) == settings::Src::Default) {
      logLine("[settings] volume new key, default %u/%u (%d dB)", (unsigned)(vidx + 1),
              (unsigned)cfg::kVolumeCount, cfg::kVolumeDb[vidx]);
    }
  }
}

// ---- 整点报时（v0.1.5，docs/adr/0022 决策 §0）----
//
// 判定是一棵决策树，顺序不能调换：
//   ① 总闸关           -> skipped, master=off      （排最前：否则看不出是谁挡的）
//   ② 时间不可靠       -> skipped, time unreliable  （排在时段前：不可信的小时数
//                                                    拿去比静音窗是自欺）
//   ③ 夜间静音开且落在 21:00-08:00 -> skipped, quiet hours
//   ④ 播 + [chime] hh:00
//
// 第一个判断「是不是刚到整点」用小时数变化，见 g_lastSoundHour 的注释。
// 时段只在第 ③ 层判，且只读 cfg_g_sound_quiet() 一个开关 ——
// 这一支里不存在任何小时数常量（ADR-0022：夜间静音是全系统唯一时段判断点）。

// 夜间静音窗判定。窗跨零点（21 -> 08），所以是「或」不是「且」。
// 边界取左闭右开：「21:00 已经很晚了」进窗，「08:00 该起了」出窗。
bool isQuietHour(int hour) {
  const int start = (int)cfg::kQuietStartHour;
  const int end = (int)cfg::kQuietEndHour;
  if (start <= end) {
    return hour >= start && hour < end;
  }
  return hour >= start || hour < end;
}

// ---- 夜间档的三处接线（v0.2.0 第②步，docs/adr/0026）----
//
// 1) 轮询基线：白天/省电/夜间三套值，只由这里切换 —— snapshot/todo 两个模块
//    本身不认识时钟，也不认识电压，这是「时段判断只在 main 一处」的具体做法。
//
// v0.2.3 起多一个维度：省电档（电压低）与夜间档（钟点晚）都能拉长轮询，两者
// **同时成立时取更长的那个**，而不是相乘 —— 相乘会让夜里低电压变成 2 小时一次
// 快照，屏幕上的数据陈旧到没有意义，而省电收益只是线性的。
void setPollBase(bool night, bool eco) {
  uint32_t snap = cfg::kSnapshotPollMs;
  uint32_t todo = cfg::kTodoPollMs;
  if (eco) {
    snap = cfg::kEcoSnapshotPollMs;
    todo = cfg::kEcoTodoPollMs;
  }
  if (night) {
    // 夜间值本身就比省电值长（600 s > 60 s、1800 s > 900 s），直接覆盖。
    snap = cfg::kNightSnapshotPollMs;
    todo = cfg::kNightTodoPollMs;
  }
  snapshot::setBaseIntervalMs(snap);
  todo::setBaseIntervalMs(todo);
  // 缓一份给日志用：两个模块只有 setter、没有 getter，而 [pwr]/[night] 两条
  // 日志都要报「当前实际生效的周期」，各自重算一遍必然与这里漂移。
  g_pollSnapMs = snap;
  g_pollTodoMs = todo;
}

// 1b) 电压分档判定（v0.2.3）：带迟滞，只在档位翻面时动作。
//
// 为什么必须写成一个函数、而不是在采样那一行直接赋 g_eco：档位会改轮询基线，
// 而轮询基线的唯一入口是 setPollBase()。判定与动作放在一起，切换路径才只有一条。
//
// 迟滞的两个阈值不同（进 4.05 / 出 4.10）。只有一个阈值会在电平噪声上反复翻面，
// 每翻一次都要重设两个模块的基线，代价是一整段轮询被重置。
void updatePowerTier(float packV) {
  if (cfg::kEcoForceTest) {
    packV = 3.80f;  // bringup 专用：假装低电压，用来在没有放电条件时验行为
  }
  if (packV < cfg::kPackValidV) {
    return;  // 还没读到有效电压：保持现状，别把 0 V 当成「充满」
  }
  bool eco = g_eco;
  if (!eco && packV <= cfg::kEcoEnterV) {
    eco = true;
  } else if (eco && packV > cfg::kEcoExitV) {
    eco = false;
  }
  if (eco == g_eco) {
    return;
  }
  g_eco = eco;
  setPollBase(g_night, g_eco);
  logLine("[pwr] tier=%s (V=%.3f, enter %.2f/exit %.2f, snap %lu ms, todo %lu ms)",
          eco ? "eco" : "full", (double)g_packV, (double)cfg::kEcoEnterV, (double)cfg::kEcoExitV,
          (unsigned long)g_pollSnapMs, (unsigned long)g_pollTodoMs);
}
// 2) 「此刻该不该在夜间档」= 总闸开 ∧ 落在时段内 ∧ 不在按键宽限内。
//    宽限期用**有符号**比较：millis() 约 49.7 天回绕，"截止时刻 - 现在"
//    在回绕点附近用无符号减法依然正确，而直接比大小会翻车。
bool wantNightNow() {
  if (cfg::kNightForceTest) {
    // bringup 专用（config.h 里那个 false 不许进仓库）：忽略小时数，只保留
    // 按键宽限期这一条，否则「唤醒 60 秒」这条断言白天根本验不出来。
    return (int32_t)(g_nightWakeUntil - millis()) < 0;
  }
  if (!cfg_g_sound_quiet()) {
    return false;  // 总闸关 = 整套夜间行为失效（ADR-0026 §9，语义反向）
  }
  if (!isQuietHour(workclock::now().hour)) {
    return false;
  }
  return (int32_t)(g_nightWakeUntil - millis()) < 0;
}

// 3) 状态迁移：日志、轮询基线、脏标记一次做完。
//    三个状态（g_night / g_state.nightMode / 两个模块的基线）分开赋值过一次
//    就会漂移 —— 曾经在别处出现过「屏上已经是夜间档、轮询还是 15 秒」的中间态。
void applyNight(bool on) {
  if (on == g_night) {
    return;
  }
  g_night = on;
  g_state.nightMode = on;
  setPollBase(on, g_eco);
  g_dirty = true;  // ADR-0026 §7：边界立刻整帧刷一次，不等下一个分钟节拍
  logLine("[night] %s (quiet=%s eco=%s hour=%02d, snap %lu ms, todo %lu ms)", on ? "enter" : "exit",
          cfg_g_sound_quiet() ? "on" : "off", g_eco ? "on" : "off", (unsigned)workclock::now().hour,
          (unsigned long)g_pollSnapMs, (unsigned long)g_pollTodoMs);
}

// ---- 设置版面的声音试听（v0.1.5，docs/adr/0022）----
//
// 按 nvsKey 判断「刚刚切的是不是声音三项」，不用硬编码下标：以后往注册表
// 里插新项时，下标会静默错位，而 key 永远对得上。
//
// 三类行为（用户拍板）：
//   切「声音」总闸   -> 响（无论变成开还是关：这一下在确认按键生效）
//   切「整点报时」   -> 响
//   切「夜间静音」   -> 响
// 一律**不受总闸约束**（Q5-A）。代价写在注释里但代码不额外处理：
// 总闸关着时切子项仍会出声，这是刻意的 —— 试听是界面反馈，不是提示音。
//
// 位置在 maybeChime() 之前：anonymized namespace 里的函数靠前面的定义，
// 而按键分发（runInput 附近的 switch）在本文件更早处调用它，所以真正
// 需要的是这一层声明可见 —— 由前面的 isQuietHour/maybeChime 块保证。
void previewSoundSetting() {
  const size_t row = settings::selected();
  if (row >= settings::count()) {
    return;
  }
  const char *key = settings::table()[row].nvsKey;
  if (key == nullptr) {
    return;
  }
  // 按 nvsKey 匹配而不是按行号：以后往注册表中间插项时，行号会整体挪位，
  // 硬编码下标的代码会静默地对错行（settings::indexOfNvsKey 就是为这件事加的）。
  //
  // volume 也在这张表里（docs/adr/0023）：它是「有值」的那一项，但试听的
  // 语义和三个开关一样 —— 按一下要让用户听见刚才切到哪一档。
  // 音量档位在 sound.cpp 的 openStream() 里读，所以这里只要出声，
  // 出来的自然就是新档位，不需要额外把档位传进去。
  const bool isSoundRow = strcmp(key, "sound") == 0 || strcmp(key, "chime") == 0 ||
                          strcmp(key, "quiet") == 0 || strcmp(key, "volume") == 0;
  if (!isSoundRow) {
    return;
  }
  if (!sound::ready()) {
    logLine("[snd] preview skipped, not ready (%s)", sound::reason());
    return;
  }
  // 打返回值：playChime() 在 g_busy 或 !g_ready 时直接返回 false 且不出声，
  // 光打一行 "preview volume" 分不清「响了」还是「被重入保护挡掉了」。
  const bool said = sound::playChime();
  logLine("[snd] preview %s say=%d", key, said ? 1 : 0);
}

void maybeChime() {
  const tu::DT &t = workclock::now();
  const int hour = (int)t.hour;

  if (!g_soundHourSeeded) {
    // 开机/首次进入这一支：只落种子，不判整点。
    g_soundHourSeeded = true;
    g_lastSoundHour = hour;
    return;
  }
  if (hour == g_lastSoundHour) {
    return;  // 没跨小时
  }
  g_lastSoundHour = hour;

  // 到这里 = 刚跨过一个整点（小时数变了）。
  if (!cfg_g_sound_master()) {
    logLine("[chime] skipped, master=off");
    return;
  }
  if (!timesync::synced()) {
    logLine("[chime] skipped, time unreliable");
    return;
  }
  if (cfg_g_sound_quiet() && isQuietHour(hour)) {
    logLine("[chime] skipped, quiet hours");
    return;
  }
  if (!cfg_g_sound_chime()) {
    // 总闸开、时间可信、不在静音窗，但这一项被单独关掉了。
    logLine("[chime] skipped, chime=off");
    return;
  }

  logLine("[chime] %02d:00", hour);
  if (!sound::playChime()) {
    // 不抛错、不重试：串口已经有一行说明，喇叭不响是看得见的事实。
    logLine("[chime] play failed (%s)", sound::reason());
  }
}

}  // namespace

void setup() {
  Serial.begin(115200);
#if defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT
  // USB Serial/JTAG 的写是**阻塞**的，而且默认放得比想象中宽。
  // 框架源码（cores/esp32/HWCDC.cpp）：
  //   :105  static uint32_t tx_timeout_ms = 100;                ← 默认 100 ms
  //   :590  xRingbufferSend(tx_ring_buf, ..., tx_timeout_ms)    ← 按这个值等
  //   :582  const uint32_t max_consec_timeouts = 20;            ← 一次 write 最多连等 20 次
  //   :646  while (connected && tries && uxItemsWaiting)        ← 拆包场景再等一遍
  // 所以主机那头一开始不读（串口工具退出、进程被杀、线松了但没掉枚举），
  // 缓冲区写满后 **一次 println 最多能卡 20 × 100 ms = 2 秒**。
  // 主循环每秒打一两行日志时，它永远追不上 —— 表现就是整块屏幕冻住、
  // 按键全无反应，跟死机一模一样，拔插 USB 或者按复位又好了。
  // 设成 0：缓冲区满就丢字节，绝不等待。日志宁可少，也不能拖死主循环。
  Serial.setTxTimeoutMs(0);
#endif
  delay(300);

  input::begin();
  input::suppressBootFor(cfg::kBootKeyIgnoreMs);  // 上电 1 秒内丢弃 BOOT

  if (!g_lcd.begin()) {
    Serial.println("[fatal] display init failed");
    while (true) {
      delay(1000);
    }
  }
  // 顺序有讲究：先让对比度落到默认档（免得读 NVS 前那几帧白屏），
  // 再由 loadSettingsFromNvs() 读回真值并重新 setContrast。
  // 读回必须在 g_lcd.begin() 之后（apply 要能真的设对比度），
  // 在 printBootReport() 之前（开机报告要打出 src=）。
  g_lcd.setContrast(cfg::kContrastLevels[cfg::kContrastDefaultIdx]);

  fillFakeData();
  clockSelfTest();
  fontSelfTest();  // 字库已经 init 过，getUTF8Width 从这里开始才可用

  // 设置读回放在这里：lcd.begin() 已过（apply 能生效），自检报告还没开始
  // 读任何串口注意力。settings::loadAll() 里对越界项打的那一行 out of range
  // 因此不会被淹没在几十行自检输出里 —— A5 断言 4 就是靠找到这一行。
  loadSettingsFromNvs();

  // 宠物：读回 bondDays（v0.1.3）。放在设置读回之后、首帧之前 ——
  // 首帧就该是「第 N 天」的鹅，而不是先画一只没围巾的、下一秒再补上。
  // 首次开机这里会打 0：真正登记第 1 天在 loop 的第一次 tick（需要可信时间）。
  pet::begin();
  logLine("[pet] bond days=%lu", (unsigned long)pet::bondDays());

  // ---- M2 第 1+2 步：I2C 总线 + SHTC3 ----
  // 总线先建，扫描一次把整条线上的从设备列出来（这块板上应有 0x18 / 0x40 / 0x51 / 0x70）。
  // 失败也不至于让设备变砖：屏幕不依赖 I2C，最坏情况是温湿度那几个字停在占位值。
  if (i2cbus::begin(cfg::kI2cSda, cfg::kI2cScl)) {
    logLine("[i2c] bus up (sda=%d scl=%d)", cfg::kI2cSda, cfg::kI2cScl);
    i2cbus::scan();
  } else {
    logLine("[i2c] bus init FAILED (err=%d)", i2cbus::lastError());
  }

  if (shtc3::begin()) {
    sensorSelfTest();
  } else {
    logLine("[shtc3] init FAILED (err=%d)", i2cbus::lastError());
  }
  readSensors(false);
  g_lastSensorMs = millis();

  // ---- M2 第 3 步：电量 ADC ----
  // 走 IDF 的 adc_oneshot + 曲线拟合校准，不用 analogRead()：后者拿不到校准值，
  // 毫伏数系统偏低的量足以把「满电」显示成「八成」。
  if (battery::begin()) {
    readBattery(false);
    // 连读三次打出来：这块板的分压点并了两颗 100 nF，正常应该稳定在几毫伏内。
    // 要是三次差几十毫伏，说明是开关电源纹波，界面上得再加迟滞。
    for (int i = 0; i < 3; ++i) {
      readBattery(true);
      delay(50);
    }
  } else {
    logLine("[bat] init FAILED");
  }
  g_lastBatteryMs = millis();

  // ---- M2 第 4 步：WiFi ----
  // begin() 只发起第一次连接，不等结果 —— 连上要好几秒，不能在这里阻塞。
  netwifi::begin();
  g_lastWifiMs = millis();
  syncWifiToState();

  // ---- M2 第 5 步：时钟链路 ----
  // begin() 只读 RTC，不发 NTP —— 联网校时在 loop 里由 timesync::tick() 异步推进。
  // 它会把 workclock 覆盖成 RTC 里的真实时间；RTC 不可信时保持 fillFakeData 的占位，
  // 屏上照常走秒，但 timesync::synced() 是 false，boot report 里能看出来。
  timeSelfTest();  // 先验表，再读表 —— 表错的时候后面的结果都不值得看
  timesync::begin();
  g_lastTimeSource = timesync::source();
  syncClockToState();

  // ---- SD 卡（TF）：把日志抄一份到卡上 ----
  // 放在时钟链路之后：文件名按 RTC 的真实日期取，否则会拿 fillFakeData 的
  // 占位日期建文件，跨零点时对不上。挂载失败不影响任何其他功能，
  // 只是 logLine 的 append() 变成空操作。
  sdcard::begin();

  // ---- M2 第 6 步：服务器快照 ----
  // 只挂上，不在 setup 里阻塞等 —— 第一份数据在 loop 里由 tick() 拉，
  // 拉回来之前面板二显示的是「还不知道」（空心问号），不是「全挂了」。
  snapshot::begin();
  syncServerToState();

  // 待办：先同步取一次，让首帧就是真数据（或者明确的「还没拿到」），
  // 而不是先画一拍假数据再改。
  todo::begin();
  syncTodoToState();  // 首帧就是「还没拿到」，不是先画一拍假数据

  // ---- v0.1.5：声音（docs/adr/0022）----
  // 必须在 loadSettingsFromNvs() 之后、printBootReport() 之前：
  //   之后 —— 三个开关的值已经读回来了，begin() 里的自检才知道该不该叫；
  //   之前 —— 开机报告要能打出 sound 的状态。
  // 失败是安静的降级（用户第一轮拍板）：屏上不显示「喇叭坏了」这一行，
  // 串口打一行说明足矣。整点报时那边会看到 !ready() 而直接跳过。
  if (sound::begin()) {
    logLine("[snd] ES8311 up (%s)", sound::reason());
  } else {
    logLine("[snd] init FAILED (%s) - chime disabled for this boot", sound::reason());
  }

  g_heartbeatMs = millis();
  g_heapMin = ESP.getFreeHeap();
  printBootReport();
  // A12① 的证据一半在这一行：改前基线（v0.1.6）的日志里没有它，改后的有。
  logLine("[pwr] loop yield: key %u ms, cap %u ms (ADR-0025)", (unsigned)cfg::kKeyScanMs,
          (unsigned)cfg::kMaxYieldMs);

  // 开机首帧就要正确：夜间档判定必须在第一次 paint() 之前跑一遍，否则夜里
  // 开机会先画一帧带秒针的（然后在第一个分钟节拍被撤掉）—— 用户看到的第一眼
  // 就是错的，而这条错误在串口上完全看不出来。
  // 这里不调 applyNight()：它在迁移时会打一行 [night] enter/exit，而开机这条
  // 想说的事不一样（"开机时就已经在夜间档里"），日志分开写才不会混淆时序。
  g_night = wantNightNow();
  g_state.nightMode = g_night;
  setPollBase(g_night, g_eco);
  if (g_night) {
    logLine("[night] boot in night mode (quiet=%s hour=%02d)", cfg_g_sound_quiet() ? "on" : "off",
            (unsigned)workclock::now().hour);
  }

  const uint32_t t0 = millis();
  paint();
  Serial.printf("[m1] first full frame = %u ms\n", (unsigned)(millis() - t0));
  // v0.2.2：这里**不能**调 noteActivity()。它的第二件事是「夜间档内按键 =
  // 临时解除降级 60 秒」，而开机这一下并不是按键 —— 用它会把自己刚刚在
  // 上面判定的夜间档立刻推翻，结果就是夜里冷启动后的第一分钟全速跑。
  // 实测抓到过：开机 61 s 的心跳打出 `[night] mode=0`，下一秒才 `[night] enter`。
  // 只借用它的第一件事（把空闲计时归零），LPM 从开机起算。
  g_lastActivityMs = millis();
  g_lastSecond = millis() / 1000;

  if (cfg::kThermalProbe) {
    runThermalProbe();  // 诊断完把 cfg::kThermalProbe 改回 false
    g_lastActivityMs = millis();
    g_lastSecond = millis() / 1000;
  }
}

void loop() {
  // 按键扫描必须 5 ms 一次（multi_button 的 tick 周期），所以主循环不阻塞。
  static uint32_t lastTick = 0;
  if (millis() - lastTick >= cfg::kKeyScanMs) {
    lastTick = millis();
    input::tick();
  }

  handleKey(input::drain(Key::User));
  handleBoot(input::drain(Key::Boot));

  // 秒变化：整帧重绘。
  //
  // 原本想用 refreshArea 只刷左栏那一小块，但实测秒针根本不动 ——
  // u8g2_UpdateDisplayArea 收的是「面板原生竖屏」的 tile 坐标，而整块画布是
  // 按 U8G2_R1 转置过再摆的，逻辑坐标直接换算会落到别的竖带上去，
  // 于是缓冲区里秒变了、真正送显的还是老区域。修它要把 R1 的像素映射做对，
  // 单独一轮做（§7 待验证第 5 项）。在那之前先整帧重绘：9.5 ms，一秒一次。
  //
  // LPM 下不刷：面板自刷新已降到 1 Hz，再写显存只会更糊，不如冻结画面，
  // 任意按键唤醒时整帧重画一次补上。
  const uint32_t sec = millis() / 1000;
  if (sec != g_lastSecond) {
    // 跨过去的秒要补齐。主循环被长任务（WiFi/HTTP/整帧重绘）阻塞几秒时，
    // 只 +1 会让整块表慢慢走慢；delta 用无符号减法，millis 回绕也安全。
    const uint32_t delta = sec - g_lastSecond;
    g_lastSecond = sec;

    // ---- 宠物（v0.1.3，docs/adr/0019）----
    // 一秒一次。跨天检测在 pet 内部按 60 s 节流；表情优先级也在 pet 里，
    // 这里只负责把「屏上别处已经存在的状态」翻译成信号（决定 5）。
    pet::Signals psig;
    psig.timeReliable = timesync::synced();
    // 待办出事的两条通道（v0.1.4，ADR-0020）：
    //   抓取层出问题（停更/坏行）→ todoTrouble
    //   真有条目过了期（stats.overdue）→ todoOverdue，优先级更高
    // 后者在 v0.1.3 是「本期不做」的 TODO（pet.h:52-53），新契约直接把数发下来了。
    psig.todoTrouble = g_state.todoHasData && (g_state.todoStale || g_state.todoBad);
    psig.todoOverdue = g_state.todoHasData ? g_state.todoOverdue : 0;
    // 任一台 stale 即置位（issue #49 多服务器）：鹅的「服务器异常」含义保留。
    bool serverDownNow = false;
    for (int i = 0; i < g_state.serverCount; ++i) {
      if (g_state.servers[i].stale) {
        serverDownNow = true;
        break;
      }
    }
    psig.serverDown = serverDownNow;
    // v0.2.3：档位判定收进 updatePowerTier()（迟滞 + 4.05 V 上限），这里只读结果。
    // 旧写法是 (g_packV > 0.5f && g_packV < 3.9f)，只有下限、没有上限，见 ADR-0007。
    psig.lowPower = g_eco;
    psig.openTodos = g_state.todoHasData ? g_state.todoPending : -1;
    psig.hot = (g_state.tempC >= 30.0f);  // 温湿度只做细节：太热张嘴
    psig.idleMs = millis() - g_lastActivityMs;
    pet::tick(psig, millis());

    // 表情变化才打一行（A7 第 2/3 条要靠串口说话，屏上不写字）。
    const pet::View pv = pet::sample(millis());
    if (!g_petMoodLogged || pv.mood != g_lastPetMood) {
      g_petMoodLogged = true;
      g_lastPetMood = pv.mood;
      logLine("[pet] mood=%s why=%s bond=%lu d", pet::moodName(pv.mood), pet::whyName(pv.why),
              (unsigned long)pv.bondDays);
    }

    const int prevMinute = workclock::now().minute;
    workclock::advance(delta);
    syncClockToState();
    const bool minuteTicked = (workclock::now().minute != prevMinute);

    // 每分钟一行日志：验「分有没有进位」不用盯着屏幕等一分钟。
    if (minuteTicked) {
      const tu::DT &t = workclock::now();
      logLine("[clock] 20%02d-%02d-%02d %02d:%02d:%02d", t.year % 100, t.month, t.day, t.hour,
              t.minute, t.second);
    }

    // ---- 夜间档：每秒重算一次「该不该生效」（v0.2.0，docs/adr/0026）----
    // 1 秒的判定粒度正是 21:00:00 / 08:00:00 这两个边界的精度：跨过边界的那一秒
    // 立刻就迁移，不需要额外定时器。applyNight() 内部只在状态真的翻转时才动。
    g_minuteTickNow = minuteTicked;
    applyNight(wantNightNow());

    // 面板一有独立的大时钟，秒针必须每秒跳；其余视图的页首只画到分钟，
    // 一分钟重画一次就够 —— 在 LPM 里每次重画都要先切 HPM 再等 100 ms，
    // 每秒重画等于让面板二的省电完全失效。
    //
    // 夜间档（v0.2.0，ADR-0026 §4）：秒针已经撤掉，所以面板一退化成
    // 「分钟跳变时刷一次整帧」—— 一分钟一次 vs 白天一秒一次，少两个数量级。
    // 明确不用 refreshArea()：§7 第 5 项把它定案为「不做」，失败模式是静默错位。
    if (!g_state.about) {
      if (g_state.panel == 0) {
        if (g_night) {
          // 夜间档：分钟跳变才刷，且**允许从 LPM 里被叫醒**（paint() 内部
          // 会先 setHpm 再写）。白天那条 `!g_lpm` 的判断在这里必须让位，
          // 否则夜间档一进 LPM 就再也不刷新 —— 分钟跳永远不更新。
          if (minuteTicked) {
            g_dirty = true;
          }
        } else if (!g_lpm) {
          g_dirty = true;
        }
      } else if (minuteTicked) {
        g_dirty = true;
      }
    }

    // ---- 整点报时（v0.1.5，docs/adr/0022 决策 §0）----
    // 放在秒节拍里、且放在 g_dirty 判定之后：报时是「说得出口的副作用」，
    // 不该影响重绘节奏。playChime() 会阻塞约 170 ms（含 10 ms 功放建立），
    // 这一秒的脏标记已经置过，画面不会因此掉一帧。
    maybeChime();
  }

  // 对比度角标 / 预留提示到期后要擦掉
  if (g_contrastHintUntil != 0 && (int32_t)(millis() - g_contrastHintUntil) >= 0) {
    g_contrastHintUntil = 0;
    g_dirty = true;
  }
  if (g_bootHintUntil != 0 && (int32_t)(millis() - g_bootHintUntil) >= 0) {
    g_bootHintUntil = 0;
    g_dirty = true;
  }

  // 温湿度 60 秒一次。单次采样在 I2C 上约 70 ms（唤醒 50 + 测量 20），
  // 这个时长会让秒边界掉一拍 —— 所以下面用 delta 补齐而不是固定 +1。
  if (millis() - g_lastSensorMs >= cfg::kSensorPollMs) {
    g_lastSensorMs = millis();
    readSensors(true);
  }

  // 电量 60 秒一次。只打日志，不无条件置脏 —— 电压在几毫伏内晃是常态，
  // 每分钟为它重画一帧不值当；百分比真变了 readBattery() 自己会置脏。
  if (millis() - g_lastBatteryMs >= cfg::kBatteryPollMs) {
    g_lastBatteryMs = millis();
    readBattery(true);
  }

  // WiFi 状态机 100 ms 走一格。它内部有 15 s 尝试超时与 5/10/20/40/60 s 退避，
  // 调得太稀会让退避计时失真；调得太密则是无意义地查 WiFi.status()。
  if (millis() - g_lastWifiMs >= cfg::kWifiTickMs) {
    g_lastWifiMs = millis();
    netwifi::tick();
    if (syncWifiToState()) {
      // WiFi 刚连上（或刚掉）时立刻补一次远端数据。
      // 不这么做的话，开机那一次必然失败的请求会把周期推到下一个退避档，
      // 于是「网早就通了，数据还没来」会持续好几分钟。
      snapshot::requestRefresh();
      todo::requestRefresh();
    }
  }

  // bringup 开关：验证重连链用，正常固件 kWifiDropTestMs = 0 永不触发。
  if (cfg::kWifiDropTestMs > 0 && !g_dropTestDone && millis() >= cfg::kWifiDropTestMs) {
    g_dropTestDone = true;
    netwifi::debugDropLink();
  }

  // 时间源调度：非阻塞。联网后自动发起 SNTP，成功即写回 RTC；
  // 之后每 24 小时重校一次（RTC 的日累积误差要靠它压住）。
  timesync::tick();
  if (timesync::source() != g_lastTimeSource) {
    g_lastTimeSource = timesync::source();
    syncClockToState();
    g_dirty = true;
  }

  // 心跳：60 秒一行，事件行（按键 / WiFi / 快照 / 待办 / 停更）照旧立即输出。
  //
  // A4 要求"每 60 秒一行心跳"。它不只是"证明还活着" —— 长时间通电时，
  // 这一行是唯一能事后回答"堆有没有在漏、WiFi 有没有掉过、轮询还在不在跑"的证据。
  // g_heapMin 记的是启动以来最小值：只看瞬时值分不清"一直很少"和"刚刚掉了"。
  if (millis() - g_heartbeatMs >= 60000) {   // 无符号减法，millis 回绕也安全
    g_heartbeatMs = millis();
    const uint32_t heap = ESP.getFreeHeap();
    if (g_heapMin == 0 || heap < g_heapMin) {
      g_heapMin = heap;
    }
    const snapshot::Data &sd = snapshot::data(0);
    const todo::Data &td = todo::data();
    logLine("[hb] up=%lus heap=%luB min=%luB rssi=%d srvPoll=%lu todoPoll=%lu lpm=%d eco=%d snap=%lu",
            (unsigned long)(millis() / 1000), (unsigned long)heap,
            (unsigned long)g_heapMin, netwifi::rssi(), (unsigned long)sd.pollCount,
            (unsigned long)td.pollCount, (int)g_lpm, (int)g_eco,
            (unsigned long)g_pollSnapMs);

    // v0.2.0：让出参数在 setup() 已打过一行，但开机横幅在 USB CDC 上抓不到
    // —— ESP32-S3 的 USJ 口在复位时会重新枚举，主机来不及打开端口，复位后
    // 头一两秒的输出直接丢进虚空。所以首次心跳（60 s，此时主机一定已经连着）
    // 再打一遍，让"这版固件的让出节拍是多少"在台账里始终可见。
    if (millis() < 120000) {
      logLine("[pwr] loop yield: key %u ms, cap %u ms",
              (unsigned)cfg::kKeyScanMs, (unsigned)cfg::kMaxYieldMs);
      // 夜间档状态同理（v0.2.2）：开机是不是已经落在夜间档里，只在 setup()
      // 那一行说过一次，而那行在 USJ 上抓不到。A15 的「秒针消失」若发生在
      // 开机第一秒，事后唯一能确认它的就是这一行。
      logLine("[night] mode=%d quiet=%s eco=%d hour=%02d window %02u:00-%02u:00 snap=%lu todo=%lu",
              (int)g_night, cfg_g_sound_quiet() ? "on" : "off", (int)g_eco,
              (unsigned)workclock::now().hour, (unsigned)cfg::kQuietStartHour,
              (unsigned)cfg::kQuietEndHour, (unsigned long)g_pollSnapMs,
              (unsigned long)g_pollTodoMs);
      // 挂载结果同样要说一遍：setup() 里那行 `[sd] mounted ...` 在 USJ 上抓不到。
      sdcard::report();
      // v0.2.3：电压分档的判定结果同理。`[pwr] tier=` 只在**档位翻面**时打，
      // 而开机那一次翻面（false -> eco）正好落在 USJ 抓不到的窗口里 —— 所以
      // 这里补一条「当前是什么档、电压多少」，让 A16① 能事后从台账核对。
      logLine("[pwr] tier=%s V=%.3f enter %.2f/exit %.2f (forced=%d)", g_eco ? "eco" : "full",
              (double)g_packV, (double)cfg::kEcoEnterV, (double)cfg::kEcoExitV,
              (int)cfg::kEcoForceTest);
      // v0.2.1：卡上的日志只能用串口回读（这个口被设备的 FATFS 独占，主机拿不到
      // 盘符），所以把命令本身也打出来 —— 不然没人知道有这个开关。
      logLine("[sd] serial cmd: dump [YYYYMMDD] | ls");
    }
  }

  // v0.2.1：串口回读命令（dump / ls）。无输入时只是两次 Serial.available()，
  // 不影响 5 ms 的让出节拍；回读本身是同步的，跑完才继续下一行代码。
  sdcard::poll();

  // SD 卡台账：每 5 分钟打一行文件大小（tick 内部自己节流）。
  // 放在心跳之后，不额外占用一个 millis() 分频。
  sdcard::tick();

  // 服务器快照：非阻塞，联网后每 15 秒拉一次。失败不清旧数据 ——
  // 屏上宁可显示「42 秒前的读数 + 停更标记」，也不要一片空白。
  todo::tick();
  if (syncTodoToState()) {
    g_dirty = true;
  }

  snapshot::tick();
  if (syncServerToState()) {
    g_dirty = true;
  }

  // ---- 动画窗口（v0.1.3，docs/adr/0019 决定 6 / 决定 7）----
  // 8 Hz 只在这一小段里存在：切档只在跨过档位边界时发生，每帧都写 0xB2
  // 等于把「窗口」变回常驻写入。窗口外一直是 1 Hz。
  //
  // v0.2.0：夜间档内**不开启**这个窗口（ADR-0026 §6）—— 那几秒是全帧重画 +
  // 面板高频自刷新，是全项目瞬态功耗最高的一段，而夜里没人看得见鹅的表情。
  // 注意这里挡的是「进窗口」，不是「缩短窗口」：pet::tick() 照常跑（表情与
  // 心情还在推进，只是不呈现），明早一恢复就是当前状态，不会补播一夜的动画。
  //
  // v0.2.3：省电档（电压低）同样整段不开（ADR-0026 第 11 条）。旧行为是缩短到
  // 3 s（pet.cpp 的 kBurstLowBatMs），但省电档要省的是**瞬态峰值**，缩短只是少
  // 抖几秒；而且低电压下大量写入更容易把电压再拉低一截。于是改成一律不开。
  const uint32_t nowMs = millis();
  const bool wantBurst =
      pet::burstActive(nowMs) && !g_state.about && g_state.panel == 0 && !g_night && !g_eco;
  if (wantBurst && g_panelHz != 8) {
    g_lcd.setPanelHz(8);
    // 切档后立刻回 HPM：LPM 下写进显存要等约 1 s 才可见，动画会被吞掉。
    g_lcd.setHpm();
    g_panelHz = 8;
    g_lpm = false;
    logLine("[pet] anim burst: 0xB2=0x05 (8 Hz)");
  } else if (!wantBurst && g_panelHz != 1) {
    g_lcd.setPanelHz(1);
    g_lcd.setHpm();  // 窗口结束时面板仍是亮的，回 1 Hz 后由既有 30 s 空闲规则决定是否进 LPM
    g_panelHz = 1;
    g_lpm = false;
    logLine("[pet] anim idle: 0xB2=0x02 (1 Hz)");
  }
  if (wantBurst && (uint32_t)(millis() - g_lastAnimMs) >= pet::burstStepMs()) {
    // 8 Hz 的帧节拍。窗口内整帧刷（ADR-0019 决定 8 明确不碰 R1 的 tile 映射，
    // 因为 8 Hz 低于 §7 第 5 项给局部重绘定的 ≥10 fps 重开线）。
    g_lastAnimMs = millis();
    g_dirty = true;
  }

  // 夜间档的**呈现吸收**（v0.2.0，ADR-0026 §5）。
  //
  // 这一条是整套夜间省电里最容易写错、也最容易被自己破坏的一条：
  // 轮询到新数据 -> syncServerToState()/syncTodoToState() 置脏 -> 立刻画一帧。
  // 于是「10 分钟拉一次」被一次到达事件打回「拉了就画」，省下的轮询又被画回去。
  //
  // 在夜间档里，脏标记只允许在「本轮跨过分钟」时被兑现；其余时刻一律丢弃
  // —— 丢掉的不是数据（数据已经在 g_state 里），只是那一次重绘。下一个分钟
  // 节拍会把最新状态整帧画上去，最多晚 60 s。
  //
  // 例外是**关于页**（含设置版面）：它不是「数据面板」，上面每一行的变化都
  // 意味着人刚按过键；而且提示角标（对比度/"预留"）到期要擦掉，若被吸收，
  // 一个 2 秒的角标会在夜里挂 60 秒。所以 about 开着时不做吸收。
  if (g_night && !g_minuteTickNow && !g_state.about) {
    g_dirty = false;
  }

  if (g_dirty) {
    if (g_lpm) {
      g_lpm = false;
      logLine("[pwr] wake to HPM");
    }
    paint();
  }
  g_minuteTickNow = false;  // 「本轮」用过了就作废，别让它跨轮生效

  // 空闲进 LPM：全反射屏不熄屏，只把面板自刷新降到低频。
  //
  // 但**面板一不进 LPM**：它每秒都要跳一次秒针，写显存前必须先切回 HPM
  // 再等 100 ms（见 RlcdDisplay::refreshAll），也就是说进 LPM 之后每秒都得
  // 来回切一次 —— 不但省不到电，还白搭 100 ms 和一次模式切换。
  // 更早的版本没区分这一条，结果开机 30 秒后进 LPM，秒针就此冻住再也不动。
  //
  // 设置版面也不进 LPM（v0.1.1，docs/adr/0017 Q11-a）：设置版面开着时，
  // 按一下 BOOT 的响应是「NVS 写入 + 整行重画」，而 LPM 下这次写入要等
  // 约 1 秒才真正落到闪存。那一秒里按键像失灵 —— 用户不知道自己做错了
  // 什么，只会再按几下，于是连续写好几次。
  //
  // v0.2.0：夜间档下面板一**可以**进 LPM 了（ADR-0026）。原来不让它进的理由是
  // 「每秒都要跳秒针，进出 LPM 反而更贵」；夜间档已经没有秒针，一分钟才写一次，
  // 于是 LPM 的代价变成「分钟跳最多晚约 1 秒」，这是明写进 ADR 的已接受副作用。
  const bool clockVisible = (!g_state.about && g_state.panel == 0 && !g_night);
  const bool settingsVisible = g_state.about && g_state.aboutSettings;
  if (!g_lpm && !clockVisible && !settingsVisible &&
      (millis() - g_lastActivityMs) > cfg::kIdleToLpmMs) {
    g_lcd.setLpm();
    g_lpm = true;
    logLine("[pwr] idle %u s -> LPM (0x39)", (unsigned)(cfg::kIdleToLpmMs / 1000));
  }

  // ---- 让出 CPU 到下一个到期节拍（v0.2.0 第①步，docs/adr/0025）----
  //
  // M0–M10 的 loop() 是忙等：一轮把十余处 millis() 判完就立刻进入下一轮，
  // 没有任何一处主动让出，于是「空闲」在固件里根本不存在 —— 屏幕每秒只用掉
  // 13 ms（draw 3.4 + flush 9.6），剩下 98.7% 的墙钟全部烧在空转上。
  //
  // 这里只算「按键扫描」一个节拍，因为它是全表最短的 5 ms：WiFi 状态机 100 ms、
  // 宠物动画 125 ms、秒边界 1 s、快照 15 s、温湿度/电量/心跳 60 s、待办 5 min、
  // SNTP 重校 24 h 都比它长，所以按 5 ms 让出**不会有任何节拍被饿着**。这同时
  // 关掉了 ADR-0025 列为最大风险的那条路：不存在「新增一个分频器、忘了登记进
  // 节拍表、于是某个功能静默停更」—— 因为没有表可以忘。
  // timesync::tick() / snapshot::tick() / todo::tick() 三支仍每轮无条件调用：
  // 它们内部自己按 millis() 分频，最细的内部粒度（20 s 的 NTP 等待、100 ms 的
  // WiFi 之外）远粗于 5 ms，200 Hz 的调用频率对它们等于没有变化。
  //
  // 时长由 lastTick + kKeyScanMs 算，不写死：一轮里干了多少活（整帧 9.5 ms、
  // I2C 单次 70 ms、HTTP 握手）会被自动扣掉，节拍不会因为「活变多」而整体变慢。
  // 忙等时代这一点靠 `lastTick = millis()` 隐含做到，改完必须显式保住。
  //
  // 不用 light sleep：四条理由见 ADR-0025「被否决的选项」。delay() 走 vTaskDelay，
  // 让出期间 WiFi/lwIP 的正常调度不受影响，millis() 也不会有 tickless 补偿那类漂移。
  const uint32_t due = lastTick + cfg::kKeyScanMs;
  const int32_t waitMs = (int32_t)(due - millis());
  if (waitMs > 0) {
    const uint32_t nap = (uint32_t)waitMs;
    delay(nap > cfg::kMaxYieldMs ? cfg::kMaxYieldMs : nap);
  }
}
