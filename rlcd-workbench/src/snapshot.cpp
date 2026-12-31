#include "snapshot.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "jsonfield.h"
#include "net_wifi.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#define MONITOR_KEY ""
#endif

namespace snapshot {
namespace {

// 每台服务器各自的 host 与 key。真实值只在 gitignored secrets.h；这里的 #ifndef
// 占位保证 clone 下来不配 secrets.h 也能用 example.com 编译。
// server 0 未单独配 host 时回退 RLCD_DATA_HOST；任一 KEY 缺省回退 MONITOR_KEY。
#ifndef RLCD_SERVER_0_HOST
#define RLCD_SERVER_0_HOST RLCD_DATA_HOST
#endif
#ifndef RLCD_SERVER_1_HOST
#define RLCD_SERVER_1_HOST RLCD_DATA_HOST
#endif
#ifndef RLCD_SERVER_2_HOST
#define RLCD_SERVER_2_HOST RLCD_DATA_HOST
#endif
#ifndef RLCD_SERVER_3_HOST
#define RLCD_SERVER_3_HOST RLCD_DATA_HOST
#endif
#ifndef RLCD_SERVER_0_KEY
#define RLCD_SERVER_0_KEY MONITOR_KEY
#endif
#ifndef RLCD_SERVER_1_KEY
#define RLCD_SERVER_1_KEY MONITOR_KEY
#endif
#ifndef RLCD_SERVER_2_KEY
#define RLCD_SERVER_2_KEY MONITOR_KEY
#endif
#ifndef RLCD_SERVER_3_KEY
#define RLCD_SERVER_3_KEY MONITOR_KEY
#endif

struct SrvCfg {
  const char *host;
  const char *key;
};

const SrvCfg g_cfg[cfg::kMaxServers] = {
    {RLCD_SERVER_0_HOST, RLCD_SERVER_0_KEY},
    {RLCD_SERVER_1_HOST, RLCD_SERVER_1_KEY},
    {RLCD_SERVER_2_HOST, RLCD_SERVER_2_KEY},
    {RLCD_SERVER_3_HOST, RLCD_SERVER_3_KEY},
};

Data g_data[cfg::kMaxServers];
uint32_t g_lastAttemptMs[cfg::kMaxServers] = {};
uint32_t g_pollIntervalMs[cfg::kMaxServers] = {};
uint32_t g_failStreak[cfg::kMaxServers] = {};
bool g_everLoggedFail[cfg::kMaxServers] = {};
bool g_loggedKeys[cfg::kMaxServers] = {};
bool g_force = false;

// 响应缓冲仍单份：tick 每轮只串行拉一台，不会两台同时往里写。
char g_body[cfg::kHttpResponseMax + 1];

void logLine(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  char buf[192];
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.println(buf);
}

Probe probeFromField(const char *key) {
  double v = 0;
  if (!jsonfield::number(g_body, key, &v)) {
    return Probe::Unknown;  // 字段缺失或为 null —— 不是失败
  }
  return (v >= 1.0) ? Probe::Ok : Probe::Fail;
}

// 把 KB 折成人类看得懂的字符串。
// 内存用 MB 整数（本机 1682 MB，用 GB 一位小数一档就是 102 MB ≈ 6 %，太糊）；
// 磁盘用 GB 一位小数（40 GB 写成 40960 M 只是噪音）。单位由量级决定。
void formatMem(char *out, size_t cap, double totalKb, double usedKb, double freeKb) {
  snprintf(out, cap, "%dM/%dM/%dM", (int)lround(usedKb / 1024.0),
           (int)lround(freeKb / 1024.0), (int)lround(totalKb / 1024.0));
}

void formatDisk(char *out, size_t cap, double totalKb, double usedKb, double availKb) {
  snprintf(out, cap, "%.1fG/%.1fG/%.1fG", usedKb / 1024.0 / 1024.0, availKb / 1024.0 / 1024.0,
           totalKb / 1024.0 / 1024.0);
}

bool fetchOnce(int i) {
  WiFiClientSecure client;
  // 不做证书校验：这块板只读一个自己服务器的公开监控文件，且上 TLS 会再占
  // 一份证书包（Flash 已经很紧）。同 status-oled3 的取舍。
  client.setInsecure();
  client.setTimeout(cfg::kHttpTimeoutMs / 1000);

  HTTPClient http;
  http.setTimeout(cfg::kHttpTimeoutMs);
  http.setReuse(false);

  String url = String("https://") + g_cfg[i].host + cfg::kSnapshotPath;
  if (!http.begin(client, url)) {
    ++g_data[i].failCount;
    return false;
  }
  const char *key = g_cfg[i].key;
  if (key[0] != '\0') {
    http.addHeader(cfg::kMonitorKeyHeader, key);
  }

  const int code = http.GET();
  g_data[i].lastHttpCode = code;
  if (code != HTTP_CODE_OK) {
    http.end();
    ++g_data[i].failCount;
    // 403 几乎总是「服务器还没把白名单放行」，单独报出来能省一整轮排查。
    if (code == 403 && !g_everLoggedFail[i]) {
      logLine("[snap] HTTP 403 srv=%d - monitor key rejected or nginx whitelist not updated", i);
      g_everLoggedFail[i] = true;
    }
    return false;
  }

  const String body = http.getString();
  http.end();

  const size_t n = body.length();
  g_data[i].lastLen = (uint32_t)n;
  if (n == 0 || n >= sizeof(g_body)) {
    logLine("[snap] body length %u out of range (buffer %u) srv=%d", (unsigned)n,
            (unsigned)sizeof(g_body) - 1, i);
    ++g_data[i].failCount;
    return false;
  }
  memcpy(g_body, body.c_str(), n);
  g_body[n] = '\0';

  // 双重验收：既要像 JSON，又必须带 generated_at。
  // 只看长度或只看括号会把 nginx 的错误页当成快照。
  if (g_body[0] != '{' || !jsonfield::hasKey(g_body, "generated_at")) {
    logLine("[snap] body is not a snapshot srv=%d", i);
    ++g_data[i].failCount;
    return false;
  }

  double v = 0;

  // ---- 左栏 ----
  g_data[i].hasCpu = jsonfield::number(g_body, "cpu_pct", &v);
  if (g_data[i].hasCpu) g_data[i].cpuPct = (int)v;

  double memTotal = 0, memUsed = 0, memFree = 0;
  const bool memOk = jsonfield::number(g_body, "mem_total_kb", &memTotal) &&
                     jsonfield::number(g_body, "mem_used_kb", &memUsed) &&
                     jsonfield::number(g_body, "mem_free_kb", &memFree);
  g_data[i].hasMem = memOk && memTotal > 0;
  if (g_data[i].hasMem) {
    g_data[i].memPct = (int)lround(memUsed * 100.0 / memTotal);
    formatMem(g_data[i].memDetail, sizeof(g_data[i].memDetail), memTotal, memUsed, memFree);
  }

  double diskTotal = 0, diskUsed = 0, diskAvail = 0;
  const bool diskOk = jsonfield::number(g_body, "disk_total_kb", &diskTotal) &&
                      jsonfield::number(g_body, "disk_used_kb", &diskUsed) &&
                      jsonfield::number(g_body, "disk_avail_kb", &diskAvail);
  g_data[i].hasDisk = diskOk && diskTotal > 0;
  if (g_data[i].hasDisk) {
    g_data[i].diskPct = (int)lround(diskUsed * 100.0 / diskTotal);
    formatDisk(g_data[i].diskDetail, sizeof(g_data[i].diskDetail), diskTotal, diskUsed, diskAvail);
  }

  g_data[i].hasLoad = jsonfield::number(g_body, "load1_x100", &v);
  if (g_data[i].hasLoad) g_data[i].load1 = (float)(v / 100.0);

  // ---- 右栏：六个探针 ----
  g_data[i].svcWeb = probeFromField("svc_web");
  g_data[i].svcSelect = probeFromField("svc_select");
  g_data[i].svcWb = probeFromField("svc_wb");
  g_data[i].svcApi = probeFromField("svc_api");
  g_data[i].svcUpload = probeFromField("svc_upload");
  g_data[i].svcMa12 = probeFromField("svc_ma12");

  // ---- 证书 ----
  g_data[i].hasCert = jsonfield::number(g_body, "cert_days", &v);
  if (g_data[i].hasCert) g_data[i].certDays = (int)v;

  // 首份快照把关键字段的存在性打一遍 —— 「服务器还没部署这几个字段」和
  // 「设备解析写错了」在屏上都表现为问号，这一行能一次性分清是哪种。
  if (!g_loggedKeys[i]) {
    g_loggedKeys[i] = true;
    logLine("[snap] keys srv=%d: web=%d select=%d wb=%d api=%d upload=%d ma12=%d cert=%d", i,
            (int)jsonfield::hasKey(g_body, "svc_web"),
            (int)jsonfield::hasKey(g_body, "svc_select"),
            (int)jsonfield::hasKey(g_body, "svc_wb"),
            (int)jsonfield::hasKey(g_body, "svc_api"),
            (int)jsonfield::hasKey(g_body, "svc_upload"),
            (int)jsonfield::hasKey(g_body, "svc_ma12"),
            (int)jsonfield::hasKey(g_body, "cert_days"));
  }

  g_data[i].valid = true;
  g_data[i].fetchedMs = millis();
  ++g_data[i].pollCount;
  return true;
}

// 基础轮询间隔（v0.2.0，docs/adr/0026 §5）：白天 15 s，夜间档内 10 min。
// g_pollIntervalMs[i] 是「第 i 台下一次实际等待多久」——成功时等于基线，失败时按退避上翻。
uint32_t g_baseIntervalMs = cfg::kSnapshotPollMs;

uint32_t nextPollInterval(uint32_t failStreak) {
  // 退避上限与基线取**大者**：夜间基线 10 min 本身就高于上限 2 min，
  // 若还按 2 min 封顶，失败重试会比成功轮询更密 —— 退避反而加速，
  // 而那正是最想避免的一种「越坏越忙」。
  const uint32_t cap = (cfg::kSnapshotBackoffMaxMs > g_baseIntervalMs) ? cfg::kSnapshotBackoffMaxMs
                                                                     : g_baseIntervalMs;
  uint32_t ms = g_baseIntervalMs;
  for (uint32_t j = 0; j < failStreak && ms < cap; ++j) {
    ms *= 2;
  }
  return ms > cap ? cap : ms;
}
}  // namespace

void begin() {
  for (int i = 0; i < cfg::kServerCount; ++i) {
    g_lastAttemptMs[i] = 0;
    g_pollIntervalMs[i] = 0;
    g_failStreak[i] = 0;
  }
  g_force = true;  // 开机立刻各拉一次，不等首个 15 秒周期
  // 越界（<1 或 >4）已在编译期回退缺省 1；这里只打一行日志不静默。日志仅 ASCII，
  // 不含主机名 / 别名 / 密钥。
  if (cfg::kServerCountOutOfRange) {
    logLine("[snap] server count out of range");
  }
}

void requestRefresh() { g_force = true; }

void setBaseIntervalMs(uint32_t ms) {
  if (ms == 0 || ms == g_baseIntervalMs) {
    return;
  }
  g_baseIntervalMs = ms;
  // 这里**故意不重算各台 g_pollIntervalMs**：它们此刻可能正卡在失败退避的某一档上，
  // 直接覆盖会把「刚刚失败了三次」这段历史抹平，于是下一次请求突然变密。
  // 下一次 tick 成功或失败时自然按新基线重算。
  logLine("[snap] base interval -> %lu ms", (unsigned long)g_baseIntervalMs);
}

void tick() {
  if (netwifi::state() != netwifi::State::Connected) {
    return;  // 没网不发请求，避免每次 tick 都白连一次
  }

  const uint32_t now = millis();
  // 每轮最多发一个请求：在所有到期服务器里挑最早到期的一台，避免多台并发把主循环堵住。
  int idx = -1;
  for (int i = 0; i < cfg::kServerCount; ++i) {
    const bool due = g_force || (now - g_lastAttemptMs[i]) >= g_pollIntervalMs[i];
    if (due && (idx < 0 || g_lastAttemptMs[i] < g_lastAttemptMs[idx])) {
      idx = i;
    }
  }
  if (idx < 0) {
    return;
  }
  g_force = false;
  g_lastAttemptMs[idx] = now;

  if (!fetchOnce(idx)) {
    // 失败不清数据：屏幕上宁可显示「60 秒前的读数 + 离线标记」，
    // 也不要一片空白 —— 空白分不清「服务器挂了」和「设备没联网」。
    ++g_failStreak[idx];
    g_pollIntervalMs[idx] = nextPollInterval(g_failStreak[idx]);
    logLine("[snap] fail #%lu srv=%d (http=%d), next try in %lu ms",
            (unsigned long)g_failStreak[idx], idx, g_data[idx].lastHttpCode,
            (unsigned long)g_pollIntervalMs[idx]);
    return;
  }
  if (g_failStreak[idx] > 0) {
    logLine("[snap] recovered srv=%d after %lu fail(s), back to %lu ms", idx,
            (unsigned long)g_failStreak[idx], (unsigned long)g_baseIntervalMs);
    g_failStreak[idx] = 0;
  }
  g_pollIntervalMs[idx] = g_baseIntervalMs;

  char ps[8];
  const Probe pp[6] = {g_data[idx].svcWeb,  g_data[idx].svcSelect, g_data[idx].svcWb,
                       g_data[idx].svcApi, g_data[idx].svcUpload, g_data[idx].svcMa12};
  for (int i = 0; i < 6; ++i) {
    ps[i] = (pp[i] == Probe::Ok) ? 'Y' : (pp[i] == Probe::Fail ? 'N' : '?');
  }
  ps[6] = '\0';

  logLine("[snap] ok srv=%d len=%u cpu=%d%% mem=%d%% disk=%d%% load=%.2f cert=%d probes=%s",
          idx, (unsigned)g_data[idx].lastLen, g_data[idx].cpuPct, g_data[idx].memPct,
          g_data[idx].diskPct, (double)g_data[idx].load1, g_data[idx].certDays, ps);
  logLine("[snap] srv=%d mem=%s disk=%s (Y=ok N=fail ?=field missing)", idx,
          g_data[idx].memDetail, g_data[idx].diskDetail);
}

int count() { return cfg::kServerCount; }

const Data &data(int i) { return g_data[i]; }

uint32_t ageMs(int i) {
  if (!g_data[i].valid) return UINT32_MAX;
  return millis() - g_data[i].fetchedMs;
}

bool stale(int i) {
  if (!g_data[i].valid) return false;
  return ageMs(i) > cfg::kSnapshotStaleMs;
}

bool fresh(int i) {
  if (!g_data[i].valid) return false;
  return ageMs(i) <= cfg::kSnapshotStaleMs;
}

bool hasMonitorKey(int i) { return g_cfg[i].key[0] != '\0'; }

}  // namespace snapshot
