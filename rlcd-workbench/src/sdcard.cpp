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
#include <cstdlib>
#include <cstring>
#include <strings.h>

#include "clock.h"
#include "config.h"
#include "sound.h"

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

// ---- 串口回读（v0.2.1）----
//
// 见 sdcard.h 顶部的说明：卡上的日志主机拿不到，这里留一个只读出口。
// 命令解析放在主循环里同步做（不另起任务）：回读期间别的日志本来就打不进来，
// 输出不会和心跳/快照行交错。

char g_cmd[32];
uint8_t g_cmdLen = 0;

void listLogs() {
  File dir = SD_MMC.open("/log");
  if (!dir || !dir.isDirectory()) {
    Serial.println("[sd] /log 不存在或打不开");
    return;
  }
  uint32_t n = 0;
  File entry;
  while ((entry = dir.openNextFile())) {
    Serial.printf("[sd] %-24s %u B\r\n", entry.name(), (unsigned)entry.size());
    entry.close();
    ++n;
  }
  dir.close();
  if (n == 0) {
    Serial.println("[sd] /log 是空的");
  }
}

void dumpPath(const char *path) {
  // 先把本模块的写缓冲落盘，再把同一份文件当只读打开（maxOpenFiles=5，够用）。
  if (g_file) {
    g_file.flush();
  }
  File f = SD_MMC.open(path, FILE_READ);
  if (!f) {
    Serial.printf("[sd] dump: 打不开 %s\r\n", path);
    return;
  }
  const size_t total = f.size();
  Serial.printf("\r\n===== dump %s (%u B) =====\r\n", path, (unsigned)total);

  // 这个口的发送是「非阻塞 + 满了就丢」的：main.cpp 里 setTxTimeoutMs(0)
  // （防的是主机不在时主循环被 CDC 卡住），于是 HWCDC::write() 只把数据塞进
  // **256 B** 的环形缓冲，塞不下的当次直接丢掉 —— 第一次实现正是踩了这个：
  // 256 B 一块、每块 Serial.flush()，结果回读出来的日志一行行被截断、错行。
  // 回读期间临时把超时放开，让 write() 自己等缓冲排空（USB 全速约 64 B/ms，
  // 256 B 也就 4 ms），读完再恢复成 0。
  Serial.setTxTimeoutMs(20);
  char buf[257];
  size_t sent = 0;
  for (;;) {
    const int n = f.read(reinterpret_cast<uint8_t *>(buf), 256);
    if (n <= 0) {
      break;
    }
    const size_t off = Serial.write(reinterpret_cast<const uint8_t *>(buf),
                                    static_cast<size_t>(n));
    sent += off;
    if (off < static_cast<size_t>(n)) {
      break;  // 主机在回读途中断开：别在主循环里空转
    }
  }
  Serial.setTxTimeoutMs(0);
  f.close();
  Serial.printf("\r\n===== end %s (%u/%u B) =====\r\n", path, (unsigned)sent,
                (unsigned)total);
}

// 认出来的命令返回 true（poll() 用它把「这次循环有动作」报告给主循环）。
bool handleLine(const char *line) {
  const char *p = line;
  while (*p == ' ' || *p == '\t') {
    ++p;
  }
  if (strcasecmp(p, "ls") == 0) {
    listLogs();
    return true;
  }
  if (strncasecmp(p, "dump", 4) == 0 && (p[4] == '\0' || p[4] == ' ')) {
    const char *arg = p + 4;
    while (*arg == ' ' || *arg == '\t') {
      ++arg;
    }
    char path[40];
    if (*arg == '\0') {
      if (!openToday()) {
        Serial.println("[sd] dump: 今天的文件打不开");
        return true;
      }
      snprintf(path, sizeof(path), "%s", g_path);
    } else if (*arg == '/') {
      snprintf(path, sizeof(path), "%s", arg);
    } else if (strstr(arg, ".log") != nullptr) {
      snprintf(path, sizeof(path), "/log/%s", arg);
    } else {
      snprintf(path, sizeof(path), "/log/%s.log", arg);
    }
    dumpPath(path);
    return true;
  }
  // M13 第①步（docs/adr/0028）的三个 bringup 命令。为什么放在这个串口控制台里
  // 而不是开机自测：开机那一刻人来不及说话，而命令可以「先敲，再对着板子说话」。
  //   mic [db]     回环 5 秒（边录边放），用耳朵确认「听见自己」
  //   micrec [db]  只录不放 5 秒，打印峰值 —— **定增益只能用这个**，
  //                开着播放时喇叭就在麦旁边，会啸叫到满量程，量不出真实电平
  //   micsweep     30/24/18/12 dB 各只录 4 秒，一条命令找出不削顶的档
  // 全部阻塞（期间心跳停一次），只用于 bringup，等语音功能做完就删。
  if (strncasecmp(p, "mic", 3) == 0 && (p[3] == '\0' || p[3] == ' ')) {
    if (!sound::micReady()) {
      Serial.println("[mic] ES7210 not ready");
      return true;
    }
    const char *arg = p + 3;
    while (*arg == ' ' || *arg == '\t') {
      ++arg;
    }
    float gain = -1.0f;  // <0 = 用 config.h 的默认值
    if (*arg != '\0') {
      gain = (float)atof(arg);
      Serial.printf("[mic] echo test 5 s - speak now (gain %s dB)\r\n", arg);
    } else {
      Serial.println("[mic] echo test 5 s - speak now (default gain)");
    }
    sound::echoTest(5000, gain, /*loopback=*/true);
    return true;
  }
  if (strncasecmp(p, "micrec", 6) == 0 && (p[6] == '\0' || p[6] == ' ')) {
    if (!sound::micReady()) {
      Serial.println("[mic] ES7210 not ready");
      return true;
    }
    const char *arg = p + 6;
    while (*arg == ' ' || *arg == '\t') {
      ++arg;
    }
    float gain = -1.0f;
    if (*arg != '\0') {
      gain = (float)atof(arg);
      Serial.printf("[mic] rec-only 5 s - speak now (gain %s dB)\r\n", arg);
    } else {
      Serial.println("[mic] rec-only 5 s - speak now (default gain)");
    }
    sound::echoTest(5000, gain, /*loopback=*/false);
    return true;
  }
  if (strcasecmp(p, "micsweep") == 0) {
    if (!sound::micReady()) {
      Serial.println("[mic] ES7210 not ready");
      return true;
    }
    static const float kGains[] = {30.0f, 24.0f, 18.0f, 12.0f};
    Serial.println("[mic] sweep 4 x 4 s rec-only - keep talking until done");
    for (float g : kGains) {
      sound::echoTest(4000, g, /*loopback=*/false);
    }
    Serial.println("[mic] sweep done");
    return true;
  }
  // 不认识的输入静默忽略：一次误触键盘不该在日志里留下一行噪音。
  return false;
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

bool poll() {
  if (!g_mounted) {
    g_cmdLen = 0;  // 卡不在就别攒半行命令，插回来时不该突然执行旧输入
    return false;
  }
  bool acted = false;
  while (Serial.available() > 0) {
    const int c = Serial.read();
    if (c < 0) {
      break;
    }
    if (c == '\r' || c == '\n') {
      if (g_cmdLen > 0) {
        g_cmd[g_cmdLen] = '\0';
        if (handleLine(g_cmd)) {
          acted = true;
        }
        g_cmdLen = 0;
      }
      continue;
    }
    if (g_cmdLen < sizeof(g_cmd) - 1) {
      g_cmd[g_cmdLen++] = static_cast<char>(c);
    } else {
      g_cmdLen = 0;  // 超长行整行丢弃，免得半行命令被当成完整命令执行
    }
  }
  return acted;
}

}  // namespace sdcard
