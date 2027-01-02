# 行为开关登记表

> 登记日：2026-12-30；owner：`siungolai`。到期日统一按登记日 + 60 天登记为 `2027-02-28`。
> `default` 取代码当前默认值；`status` 仅取 `active` / `graduated` / `removed`。

| flag | owner | issue | due | default | status |
|---|---|---|---|---|---|
| `ENABLE_ONBOARD_RGB` | `siungolai` | - | 2027-02-28 | on | active |
| `TIME_SCALE` | `siungolai` | - | 2027-02-28 | on | active |
| `ONBOARD_SELFTEST` | `siungolai` | - | 2027-02-28 | on | active |
| `kVoiceEchoTest` | `siungolai` | #1 | 2027-02-28 | off | active |
| `kThermalProbe` | `siungolai` | - | 2027-02-28 | off | active |
| `kEcoForceTest` | `siungolai` | - | 2027-02-28 | off | active |
| `kNightForceTest` | `siungolai` | - | 2027-02-28 | off | active |
| `kSoundSelfTest` | `siungolai` | - | 2027-02-28 | off | active |

注：`blink3/src/main.cpp` 的 `ENABLE_ONBOARD_RGB`/`TIME_SCALE`/`ONBOARD_SELFTEST` 为宏（默认 1，记 `on`）；`rlcd-workbench/src/config.h` 的 5 个 `k*` 开关为 `constexpr bool`（默认 false，记 `off`，`kVoiceEchoTest` 由 issue #1 引入）。本文件为仓库登记表，随仓库版本控制，登记项变更随 PR 同步更新。
