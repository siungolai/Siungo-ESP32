// rlcd-workbench / SD 卡（TF 卡）实现
//
// 只做一件事：把串口那套 logLine 的每一行抄一份到卡上，按天分文件。
// 为什么按天：一次长跑跨零点时，全塞进前一天的文件里以后不好找。
//
// 关键取舍（都是踩过的坑）：
//   1. **每次写完 flush()**。不 flush 的话数据留在这层的缓冲里，插拔卡或
//      断电就丢最后几十行 —— 而最后几十行正是出事时的现场。
//   2. **文件句柄常开**，不是每行 open/close。15 秒一行、一天几千行，
//      每行都走一遍 FAT 的 open 会白烧时间；只在跨天时换文件。
//   3. **写失败就当卡拔了**：置 !mounted、关句柄，之后 append() 变成空操作。
//      绝不在循环里重试 —— 卡不在时重试只会拖慢主循环（同理见 main.cpp
//      里 Serial.setTxTimeoutMs(0) 那段注释）。
//   4. 失败不 fatal。卡是附加功能，不该让面板不亮。

#include "sdcard.h"

#include <SD_MMC.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "clock.h"
#include "config.h"

namespace {

bool g_mounted = false;
File g_file;
int g_day = -1;          // 当前文件对应的「日」，跨天就换文件
char g_path[40] = "";    // /log/YYYYMMDD.log
const char *g_err = "not-mounted";
uint32_t g_nextStatMs = 0;

// 本模块自己的日志：先打串口，再抄进卡。
// 不会递归：append() 内部不打日志。
void say(const char *fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.println(buf);
  sdcard::append(buf);
}

// 打开（或保持）今天的文件。/log 目录先建出来。
bool openToday() {
  const tu::DT &t = workclock::now();
  if (g_file && t.day == g_day) {
    return true;
  }
  if (g_file) {
    g_file.flush();
    g_file.close();
  }
  SD_MMC.mkdir("/log");  // 已存在返回 false，不算错
  snprintf(g_path, sizeof(g_path), "/log/%04d%02d%02d.log", t.year, t.month, t.day);
  g_file = SD_MMC.open(g_path, "a");
  if (!g_file) {
    g_err = "open-failed";
    return false;
  }
  g_day = t.day;
  return true;
}

}  // namespace

namespace sdcard {

bool begin() {
  // 1-bit 模式：这块板只引了 CLK/CMD/D0 三根到卡槽，D1/D2/D3 没接。
  // 传 true 强制 1-bit；不传的话库会按 4-bit 去初始化然后失败。
  SD_MMC.setPins(cfg::kSdClk, cfg::kSdCmd, cfg::kSdD0);
  if (!SD_MMC.begin("/sdcard", /*mode1bit=*/true, /*format_if_mount_failed=*/false,
                    /*sdmmc_frequency=*/20000, /*maxOpenFiles=*/5)) {
    g_mounted = false;
    g_err = "mount-failed";
    Serial.println("[sd] mount failed (card absent or pins wrong)");
    return false;
  }
  g_mounted = true;
  g_err = "ok";
  g_day = -1;

  const uint64_t totalMb = SD_MMC.totalBytes() / (1024ULL * 1024ULL);
  const uint64_t usedMb = SD_MMC.usedBytes() / (1024ULL * 1024ULL);
  Serial.printf("[sd] mounted %lluMB used %lluMB type=%d\r\n",
                (unsigned long long)totalMb, (unsigned long long)usedMb,
                (int)SD_MMC.cardType());

  if (!openToday()) {
    g_mounted = false;
    Serial.println("[sd] cannot open /log/*.log");
    return false;
  }
  say("[sd] log -> %s (%lluMB free)", g_path,
      (unsigned long long)(totalMb - usedMb));
  g_nextStatMs = millis() + 300000;
  return true;
}

bool ready() { return g_mounted; }

const char *lastError() { return g_err; }

void append(const char *line) {
  if (!g_mounted || line == nullptr || *line == '\0') {
    return;
  }
  const tu::DT &t = workclock::now();
  if (!openToday()) {
    g_mounted = false;
    return;
  }
  char out[220];
  const int n = snprintf(out, sizeof(out),
                         "[%04d-%02d-%02d %02d:%02d:%02d +%lus] %s\r\n", t.year,
                         t.month, t.day, t.hour, t.minute, t.second,
                         (unsigned long)(millis() / 1000), line);
  if (n <= 0) {
    return;
  }
  const size_t want = static_cast<size_t>(n) < sizeof(out) ? static_cast<size_t>(n) : sizeof(out) - 1;
  if (g_file.write(reinterpret_cast<const uint8_t *>(out), want) != want) {
    // 卡掉了 / 写满 / 卡被拔：当它不在，别在主循环里重试。
    g_err = "write-failed";
    g_mounted = false;
    g_file.close();
    return;
  }
  g_file.flush();  // 每行都落盘：出事时最后几十行才是现场
}

void tick() {
  if (!g_mounted || millis() < g_nextStatMs) {
    return;
  }
  g_nextStatMs = millis() + 300000;  // 5 分钟一行，别把日志写成噪音
  const size_t sz = g_file ? g_file.size() : 0;
  say("[sd] %s %u B, free %lluMB", g_path, (unsigned)sz,
      (unsigned long long)((SD_MMC.totalBytes() - SD_MMC.usedBytes()) / (1024ULL * 1024ULL)));
}

void report() {
  const size_t sz = (g_mounted && g_file) ? g_file.size() : 0;
  say("[sd] state=%s path=%s size=%u B", g_err, g_path[0] ? g_path : "-",
      (unsigned)sz);
}

}  // namespace sdcard
