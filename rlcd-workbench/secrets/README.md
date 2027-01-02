# secrets/ —— 敏感信息文件夹（rlcd-workbench，issue #86）

真实凭据（WiFi SSID/密码、监控密钥、服务器 host/key）只放这个文件夹。文件夹内容被
仓库根 `.gitignore` 的 `**/secrets/*` 排除，**绝不进仓库**；入库的只有本 README 与
`secrets.h.example` 占位模板。

## 用法

```sh
cp secrets/secrets.h.example secrets/secrets.h   # Windows PowerShell: Copy-Item
```

然后编辑 `secrets/secrets.h` 填入真实值（WiFi、监控密钥、服务器 host/key）。
模板里一律占位符（如 example.com）。

## 说明

- 构建包含路径：`platformio.ini` 的 `build_flags` 已加 `-I secrets`，源码里的
  `__has_include("secrets.h")` 语义不变；不建 `secrets.h` 也能编译（走
  `src/config.h` 里的 example.com 占位符，屏幕能点亮但面板二全红）。
- 多服务器：`RLCD_SERVER_COUNT` / `RLCD_SERVER_i_HOST` / `RLCD_SERVER_i_KEY` /
  `RLCD_SERVER_i_ALIAS` 也只写在这里；真实主机与密钥**永不入库**，屏上只显示别名。
- 串口日志只用 ASCII，且不会回显任何凭据值。
