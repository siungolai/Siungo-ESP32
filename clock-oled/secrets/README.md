# secrets/ —— 敏感信息文件夹（clock-oled，issue #86）

真实凭据（WiFi SSID/密码）只放这个文件夹。文件夹内容被仓库根 `.gitignore` 的
`**/secrets/*` 排除，**绝不进仓库**；入库的只有本 README 与 `secrets.h.example`
占位模板。

## 用法

```sh
cp secrets/secrets.h.example secrets/secrets.h   # Windows PowerShell: Copy-Item
```

然后编辑 `secrets/secrets.h`，把模板里的占位符（`CHANGE_ME` 等）换成真实值。

## 说明

- **首次烧录前必须先建 `secrets/secrets.h`**：`src/main.cpp` 直接
  `#include "secrets.h"`，缺文件编译不过；未联网时屏上会给排查清单
  （提示位置也改成了 `secrets/secrets.h`）。
- 构建包含路径：`platformio.ini` 的 `build_flags` 已加 `-I secrets`，
  源码 include 与行为不变（只是文件挪了目录）。
