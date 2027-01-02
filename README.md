# Siungo-ESP32

烧鹅的 ESP32 开发项目仓库。每个子目录一个独立 PlatformIO 项目，各自带 README，可单独编译、单独烧录。

## 项目

| 目录 | 一句话 | 目标板 |
|---|---|---|
| [blink3](blink3/) | 三色定时闪烁最小示例 —— 红 1s / 蓝 1min / 绿 1h，全非阻塞。**默认点板载 WS2812 全彩灯**，一个宏切回外接三色 LED | ESP32-S3-DevKitC-1 N16R8 |
| [pin-probe](pin-probe/) | 板载 WS2812 通路自检（GPIO 21 与 GPIO 48 轮流点亮，判定板载灯到底在哪、以及板上有没有这颗灯） | ESP32-S3-DevKitC-1 N16R8 |
| [uptime-oled](uptime-oled/) | 128x64 I2C OLED（**SSD1306**）显示通电时间，每 1s 刷新。SCL→GPIO4、SDA→GPIO5，零第三方依赖裸驱；附 `tools/i2c-scan`、`tools/bus-probe` 两个硬件诊断小工程 | ESP32-S3-DevKitC-1 N16R8 |
| [dht11-oled](dht11-oled/) | **DHT11 温湿度实时监测**，每 1s 刷新屏幕。DATA→**GPIO7**、OLED SCL→GPIO4 / SDA→GPIO5；零第三方依赖自写时序；弃用 Adafruit DHT 库的原因见其 README | ESP32-S3-DevKitC-1 N16R8 |
| [clock-oled](clock-oled/) | **联网时钟**：NTP 对时后显示时间与日期，每 1s 刷新，大号 HH:MM + 日期星期。每小时自动重新对时压漂移。OLED SCL→GPIO4 / SDA→GPIO5；**需先建 `secrets/secrets.h` 填 WiFi** | ESP32-S3-DevKitC-1 N16R8 |
| [pet-oled3](pet-oled3/) | **养成类掌上宠物**（**M0 bringup 已完成，2026-10-21 上板实测通过**）：三块 SSD1306 分饰角色/数值/日志，经 **PCA9548A** 解决同址冲突；**两个轻触按钮**做「选动作 → 确认」，有源蜂鸣器出提示音。硬件接口与 `status-oled3` 完全同一套 | ESP32-S3-DevKitC-1 N16R8 |
| [status-oled](status-oled/) | **ESP32 自身状态监视器**：单屏四页（总览/身份/堆/总线），轻触按钮循环翻页，每 1s 刷新数值。**不联网、零第三方依赖、无 secrets.h**；OLED SCL→GPIO4 / SDA→GPIO5，按钮→GPIO7（与 dht11-oled 的 DATA 脚冲突，同一时间只插一个）。**已编译通过，未上板** | ESP32-S3-DevKitC-1 N16R8 |
| [status-oled3](status-oled3/) | **桌面状态显示器**（**M0 / M1a / M1b 已上板实测通过**，2026-10-17）：三块 SSD1306 分饰 ESP32 状态/阿里云服务器状态/邮箱未读数，经 **PCA9548A** 解决同址冲突；两个轻触按钮切换功能，有源蜂鸣器做通知提醒。M1b 服务器侧已部署到阿里云，设备侧持续取数中 | ESP32-S3-DevKitC-1 N16R8 |
| [rlcd-workbench](rlcd-workbench/) | **单屏多面板桌面工作台**（**v0.2.3 已上板（M11 省电三件套）**，下一步 M13 / v0.3.0：语音备忘 → 待办）：一块 4.2 寸 **400×300 全反射黑白屏**（ST7305，1bpp，**无背光**）分页显示本地 / 服务器**两个面板**（原定的 AI 对话面板本期连设计也不做），页首页尾常驻；板载 KEY + BOOT **两键**六个手势槽，含温湿度、电量、RTC 月历与待办。语音与 AI 通路**有意延期** | **Waveshare ESP32-S3-RLCD-4.2** |
| [loop-yield-probe](loop-yield-probe/) | issue #41 真机测量脚手架（**非生产固件**）：复刻 5 个草图 loop() 等待路径做 A/B 对比，附离线分析脚本 | ESP32-S3-DevKitC-1 N16R8 |

硬件与工具链参数（含实测数据）见 **[HARDWARE.md](HARDWARE.md)** —— 器件规格、接线、驱动接口与踩坑记录。

`blink3` 的外接三灯模式与 `pin-probe`、`uptime-oled` 只用标准 Arduino API；`blink3` 的板载模式用 Adafruit NeoPixel。`platformio.ini` 互相保持一致。

`clock-oled` 用 Arduino core 自带的 `WiFi`（无外部库），OLED 驱动与 `uptime-oled` 同一份裸驱。

`status-oled` 与 `status-oled3` 是两个不同的项目：前者**单屏、纯本地、零依赖、已可编译**；后者三屏 + PCA9548A + 服务器轮询，**M0 / M1a / M1b 均已上板实测通过**（2026-10-17），服务器侧产物已部署到阿里云，设备侧持续取数中。

`pet-oled3` 与 `status-oled3` 共享同一套硬件接口与驱动层（三屏 + PCA9548A + 两键 + 有源蜂鸣器），但玩法不同：前者是养成游戏内核，后者是状态聚合。

`rlcd-workbench` 是**第三种形态**：不是多块小屏拼贴，而是**一块 4.2 寸大屏**做分页全屏；目标板也从 DevKitC 换成 **Waveshare ESP32-S3-RLCD-4.2** 整板（I2C 脚位、显示驱动、按键全变）。它复用 `status-oled3` 的**软件资产**（HTTP 轮询、JSON 扁平取值器、停更判定、服务器侧脚本模式），但**不复用硬件形态与驱动层**。

## 已废止的项目

| 目录 | 一句话 | 状态 |
|---|---|---|
| [lcd1602-uptime](lcd1602-uptime/) | 16x2 字符 LCD（LCD1602 + PCF8574 I2C 背包）显示通电时间 | **已废止，未上架** |

> 代码与调试记录保留下来，供以后 1602 再上场时参考（驱动、时序、诊断工具都是完整可用的），
> 但**硬件链路一直没有调通**，因此不计入本仓库的可用项目。
>
> 2026-10-14 实测：背光亮（供电到位）、SDA/SCL 纯输入读数均为 HIGH（外部上拉在线）、
> `i2c-scan` 扫 0x08~0x77 全段**零应答且零 ERR**（总线电气正常但器件无响应）。
> 当晚追加的**终极测试推翻了"硬件坏"这个初判**：把背包整块拔下来后，
> 背光**仍然亮**、两线**仍然高**——而背光由背包上的 PCF8574 驱动，
> 器件拔掉后不可能还亮。所以真正的原因在更前面一步：
> **A 排针从未真正插进面包板，或 K 背包与屏体的 16 针并口虚接**，
> 电流根本没经过 PCF8574。**"背光亮 = 供电到位"在本机不成立。**
> 下次要做的第一步是万用表量背包排针与屏体的通断，不是改固件。
> 详见 [`HARDWARE.md`](HARDWARE.md) §3.5。

## 板载 WS2812 在 GPIO 48（已实机验证）

这是本仓库最容易踩的坑，结论先放这里：

- **板上焊好的那颗全彩灯，数据脚是 GPIO 48**（Arduino core 的 `PIN_NEOPIXEL`）。
- **只有 ESP32-S3-DevKitC-1 v1.0 有板载灯**，v1.1 起官方取消了。板子上没这颗灯，代码再对也不亮。
- 你**自己外接**的 WS2812 灯珠接在任意 IO 上（本仓库曾用 GPIO 21），两者不是一回事。
- 引脚**不要**写成 `LED_BUILTIN` / `RGB_BUILTIN`。core 2.0.17 里它们等于 `SOC_GPIO_PIN_COUNT + PIN_NEOPIXEL`（= 96），
  再被 `esp32-hal-rgb-led.c` 减 `SOC_GPIO_PIN_COUNT` 还原——属于"赌编译期常量==运行时常量"的写法。传字面量最稳。

> 2026-10-14 已在实机上确认：`blink3` 用 GPIO 48 驱动板载灯，上电白闪两下自检通过，
> 之后每秒红闪、每 60 秒蓝闪，时序与设计一致。

拿不准手上这块板到底是哪种情况，烧 `pin-probe/`，两段一试便知。

## 通用约定

- **开发环境**：VS Code + PlatformIO（Arduino 框架）。没有装 PlatformIO IDE 也能用命令行：
  ```bash
  cd <项目目录>
  pio run              # 编译
  pio run -t upload    # 烧录
  pio device monitor   # 串口监视，115200
  ```
- **板子配置**：16MB Flash + 8MB OPI PSRAM，`-DARDUINO_USB_CDC_ON_BOOT=1`，串口走板子原生 USB。
- **凭据**：WiFi 名密码等真实凭据写在各项目的 `secrets/secrets.h`（敏感信息文件夹，issue #86），已进 `.gitignore`；各项目 `secrets/` 里只留 `secrets.h.example` 模板与 README。**永远不要把 secrets.h 提交上来。**
- **构建产物**：`.pio/` 已忽略，不入库。
- **安全**：S3 的 IO 是 3.3V 电平。把 GPIO 直接短到 GND 或 3V3 会烧 IO；调试时先接线后上电。
- **平台版本**：`platformio.ini` 里除 `rlcd-workbench` 外，其余工程都写的是**未锁版本的** `platform = espressif32`（当前解析到 espressif32 7.1.3 / Arduino-ESP32 **2.0.17** / IDF 4.4.7）。`rlcd-workbench` **单独锁** `espressif32@~8.0.0`（Arduino-ESP32 3.3.12 / IDF 5.5.5）——它需要 IDF 5 的 `i2c_master` 驱动，而 2.0.17 没有。**其余工程若将来也要升版本，需单独评估 2.0.17 → 3.x 的行为变更**。
- **本地钩子**：克隆后执行 `git config core.hooksPath .githooks` 启用 pre-commit（快检）与 pre-push（编译触及项目）；显式跳过用 `SKIP_HOOKS=1` 或 `SKIP_BUILD=1`，不使用 `--no-verify`。

## 从哪个开始

- 只想点个灯 → `blink3`（README 里有两种模式的说明、接线图、限流电阻取值、`TIME_SCALE` 台架验证法）
- **板载灯不亮** → `pin-probe`（1 分钟判定：是 GPIO 号问题，还是板上根本没这颗灯）
- 要用 OLED 显示运行时长 → `uptime-oled`（屏幕探测不到时会报清楚是接线还是地址问题，并附硬件诊断工具）
- **要看这块板子现在怎么样（不联网）** → `status-oled`（单屏四页 + 按钮翻页，RAM 6.2% / Flash 8.6%，已可编译）
- **要显示时间与日期** → `clock-oled`（先建 `secrets/secrets.h` 填 WiFi，否则编译不过）
- **要测温湿度** → `dht11-oled`（DATA 接 GPIO7；屏幕会直接显示是"没接传感器"还是"线接错了"）
- **要做三块屏的项目 / 要玩 I2C 多路复用** → `pet-oled3`（**M0 已上板实测通过**，有 `src/` 固件；先读它的 `docs/策划案.md`——**硬件接口已与 `status-oled3` 对齐**，接线直接照抄）
- **要看服务器 / 邮箱 / 设备自身状态** → `status-oled3`（**M0 / M1a / M1b 已上板实测通过**，有 `src/` 固件；三屏 + 按钮 + 蜂鸣器 + 聚合端点，先读它的 [`status-oled3/docs/adr/`](status-oled3/docs/adr/)，剩余工作是证书固定与逐账号邮箱状态数组）
- **想要一块大屏做桌面工作台** → `rlcd-workbench`（**v0.2.3 已上板（M11 省电三件套）**，下一步 M13 / v0.3.0 语音备忘；4.2 寸 400×300 全反射屏 + 两键 + 两面板；先读它的 [`rlcd-workbench/README.md`](rlcd-workbench/README.md)）

## 许可

[MITNC-1.0](LICENSE) © 2026 siungolai

各子项目引用的第三方库遵循其自身协议 —— 目前只有 `blink3` 用到 [Adafruit NeoPixel](https://github.com/adafruit/Adafruit_NeoPixel)（BSD-3-Clause，由 PlatformIO 按需拉取，未 vendor 进本仓库）。
