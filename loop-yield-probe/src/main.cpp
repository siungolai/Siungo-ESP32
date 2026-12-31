/**
 * loop-yield-probe —— issue #41 真机测量脚手架（非生产固件，不进任何产品路径）。
 *
 * 背景：`uptime-oled`、`dht11-oled`、`status-oled`、`pet-oled3`、`status-oled3`
 * 五个草图 loop() 的非阻塞等待路径已补 `delay(1)` 让出 CPU（#28/#37）。本脚手架
 * 复刻该等待路径的轻量循环体，在同一块 ESP32-S3 上对比两档：
 *   A 档（基线）：去掉 `delay(1)` 的紧循环；
 *   B 档（补丁）：每轮 `delay(1)`，让出约 1 个 FreeRTOS tick。
 *
 * 采集指标（每窗口一行 CSV）：
 *   idle_hits  —— core 1 空闲 hook 回调计数（等效空闲计数器，见下）；
 *   iters      —— loopTask 迭代次数；
 *   busy_us    —— 循环体累计忙时 µs（不含 delay 让出时间）；
 *   busy_us_avg—— 平均每次迭代忙时 µs。
 *
 * 为什么用 idle hook 计数而不是运行时统计：本机预编译 `libfreertos.a` 未开
 * `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS` / `CONFIG_FREERTOS_USE_TRACE_FACILITY` /
 * `CONFIG_FREERTOS_LEGACY_HOOKS`，`uxTaskGetSystemState` /
 * `ulTaskGetIdleRunTimeCounter` / `vTaskGetRunTimeStats` 无符号、链接期即失败
 * （`status-oled/README.md:243`、`:644` 已记录）。`libesp_system.a` 导出
 * `esp_register_freertos_idle_hook_for_cpu`，可在 loopTask 所在核（core 1）注册
 * 空闲回调计数，作为 issue #41 允许的「等效空闲计数器」。该计数反映空闲任务被
 * 调度的频繁程度，不是精确 CPU 占用百分比；占用率 % 本工具链不可直接测得。
 *
 * 序列：A1（紧循环）→ B（让出）→ A2（紧循环），每档 5 个 2s 窗口，供 A/B/A
 * 漂移核验（PIPE-EVID-007/010）。
 */
#include <Arduino.h>
#include "esp_freertos_hooks.h"

namespace {

constexpr uint32_t kWindowMs = 2000;
constexpr uint32_t kWindowsPerArm = 5;
constexpr int kLightBodyWork = 16;  // 轻量体算术轮次，模拟 millis 比较 + 标志判断

enum Phase { PHASE_A1, PHASE_B, PHASE_A2, PHASE_DONE };

volatile uint32_t g_idle_hits = 0;  // core 1 空闲 hook 计数（等效空闲计数器）

Phase g_phase = PHASE_A1;
uint32_t g_window = 0;
uint32_t g_window_start = 0;
uint32_t g_iters = 0;
uint32_t g_busy_us = 0;
uint32_t g_idle_at_window_start = 0;

bool idleHookCb() {
  ++g_idle_hits;
  return false;  // 空闲自旋时尽可能快地重复调用，计数反映空闲调度频率
}

const char* phaseName(Phase p) {
  switch (p) {
    case PHASE_A1: return "A1";
    case PHASE_B:  return "B";
    case PHASE_A2: return "A2";
    default:       return "DONE";
  }
}

void startWindow() {
  g_window_start = millis();
  g_iters = 0;
  g_busy_us = 0;
  g_idle_at_window_start = g_idle_hits;
}

void finishWindow() {
  const uint32_t idle = g_idle_hits - g_idle_at_window_start;
  const uint32_t elapsed = millis() - g_window_start;
  const double avg_busy = g_iters ? static_cast<double>(g_busy_us) / g_iters : 0.0;
  // 列：arm,window,elapsed_ms,idle_hits,iters,busy_us_avg,busy_us_total
  Serial.printf("window,%s,%lu,%lu,%lu,%lu,%.1f,%lu\n",
                phaseName(g_phase), static_cast<unsigned long>(g_window),
                static_cast<unsigned long>(elapsed),
                static_cast<unsigned long>(idle),
                static_cast<unsigned long>(g_iters), avg_busy,
                static_cast<unsigned long>(g_busy_us));
  ++g_window;
}

}  // namespace

void setup() {
  Serial.begin(115200);
  delay(300);

  Serial.println();
  Serial.println("=== loop-yield-probe (#41) ===");
  Serial.printf("cpu_freq=%lu MHz tick_hz=%u loop_core=%d\n",
                static_cast<unsigned long>(ESP.getCpuFreqMHz()),
                xPortGetTickRateHz(), ARDUINO_RUNNING_CORE);

  const esp_err_t rc = esp_register_freertos_idle_hook_for_cpu(idleHookCb,
                                                               ARDUINO_RUNNING_CORE);
  Serial.printf("idle_hook_register core=%d rc=%d (ESP_OK=0)\n",
                ARDUINO_RUNNING_CORE, static_cast<int>(rc));

  Serial.println("arm,window,elapsed_ms,idle_hits,iters,busy_us_avg,busy_us_total");
  startWindow();
}

void loop() {
  if (g_phase == PHASE_DONE) {
    delay(100);
    return;
  }

  // 轻量等待路径体：复刻 5 草图非阻塞路径的 millis 比较 + 标志判断，不含屏/I2C/WiFi。
  const uint32_t t0 = micros();
  const uint32_t now = millis();
  uint32_t acc = now & 0xFFFFu;
  for (int i = 0; i < kLightBodyWork; ++i) {
    acc = (acc * 31u + 7u) & 0xFFFFu;
  }
  const bool due = (now % 1000u) == 0;  // 占位判定，不产生阻塞
  (void)due;
  const uint32_t t1 = micros();

  g_busy_us += (t1 - t0);
  ++g_iters;

  if (g_phase == PHASE_B) {
    delay(1);  // B 档：每轮让出约 1 tick；A 档紧循环不调用
  }

  if (millis() - g_window_start >= kWindowMs) {
    finishWindow();

    if (g_window >= kWindowsPerArm) {
      g_window = 0;
      if (g_phase == PHASE_A1) {
        g_phase = PHASE_B;
      } else if (g_phase == PHASE_B) {
        g_phase = PHASE_A2;
      } else {
        g_phase = PHASE_DONE;
      }
      Serial.printf("arm,%s\n", phaseName(g_phase));
    }
    if (g_phase != PHASE_DONE) {
      startWindow();
    }
  }
}
