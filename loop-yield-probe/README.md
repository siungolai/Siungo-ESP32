# loop-yield-probe

issue #41 真机测量脚手架（**非生产固件**，不进任何产品路径）。复刻 `uptime-oled`、
`dht11-oled`、`status-oled`、`pet-oled3`、`status-oled3` 五个草图 `loop()` 的非阻塞
等待路径，在同一块 ESP32-S3 上对比两档：

- **A 档（基线）**：去掉 `delay(1)` 的紧循环；
- **B 档（补丁）**：每轮 `delay(1)`，让出约 1 个 FreeRTOS tick。

## 测什么

每个 2s 窗口逐窗打印一行 CSV（`arm,window,elapsed_ms,idle_hits,iters,busy_us_avg,busy_us_total`）：

| 列 | 含义 |
|---|---|
| `idle_hits` | core 1 空闲 hook 回调计数（等效空闲计数器，见下） |
| `iters` | loopTask 迭代次数 |
| `busy_us_avg` | 单次迭代忙时 µs（不含 delay 让出时间） |
| `busy_us_total` | 窗口内循环体累计忙时 µs |

序列固定为 A1 → B → A2，每档 5 个窗口，供同机 A/B/A 漂移核验；组内漂移按 PIPE-EVID-007 取第二段 A（A2）档内部首末差，即 |A2 末值 − A2 首值|。

## 为什么用 idle hook 计数

本机预编译 `libfreertos.a` 未开 `configGENERATE_RUN_TIME_STATS` /
`configUSE_TRACE_FACILITY` / `configUSE_LEGACY_HOOKS`，`uxTaskGetSystemState` /
`ulTaskGetIdleRunTimeCounter` / `vTaskGetRunTimeStats` 无符号、链接期即失败
（`status-oled/README.md:243`、`:644` 已记录）。`libesp_system.a` 导出
`esp_register_freertos_idle_hook_for_cpu`，在 loopTask 所在核（core 1）注册空闲回调
计数，作为 issue #41 允许的「等效空闲计数器」。

> 该计数反映空闲任务被调度的频繁程度，**不是精确 CPU 占用百分比**；占用率 % 本工具链
> 不可直接测得。

## 用法

```bash
cd loop-yield-probe
pio run -t upload --upload-port COM6
pio device monitor        # 或用 tools/capture-probe.py 抓全量 CSV
python tools/analyze.py <probe-output.txt> [...]
```

## 边界

- 轻量循环体是五个草图等待路径的复刻，不含屏 / I2C / WiFi / 传感器业务体；
  绝对值只用于说明 `delay(1)` 的调度机制，不外推为各生产草图的精确占用率。
- 整机电流无电流表 / 功率计，不在本工具内测量，按未覆盖记录。
- 测量前需先备份板载 flash（读回镜像 + SHA256），测完回写恢复；备份/恢复记录见本单
  本地证据目录 `evidence/2026-12-31-41-loop-yield-real-device-compare/`（不入库）。
