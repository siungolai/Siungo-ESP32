# secrets/ —— 敏感信息文件夹（status-oled3，issue #86）

真实凭据（WiFi SSID/密码、X-Monitor-Key、TODO_DEVICE_KEY）只放这个文件夹。文件夹内容被
仓库根 `.gitignore` 的 `**/secrets/*` 排除，**绝不进仓库**；入库的只有本 README 与
`secrets.h.example` 占位模板。

## 用法

```sh
cp secrets/secrets.h.example secrets/secrets.h   # Windows PowerShell: Copy-Item
```

然后编辑 `secrets/secrets.h` 填入真实值（WiFi、MONITOR_KEY 等）。
模板里一律占位符（如 example.com）。

## 说明

- **首次编译前必须先建 `secrets/secrets.h`**：`src/health.cpp` 等处直接
  `#include "secrets.h"`，缺文件编译不过。
- 构建包含路径：`platformio.ini` 的 `build_flags` 已加 `-I secrets`，
  源码 include 与行为不变（只是文件挪了目录）。
