# NT01 测试启动与双系统注意事项（实战前必读）

> 在完成 [`DEVICE-INPUTS.md`](DEVICE-INPUTS.md) 的全部实机采集与校验之前，**请勿执行本页任何刷写命令**。

## 1. 零写入首测（推荐）

拿到 GitHub Actions 私有构建产物 `boot.img` 后，优先使用 **`fastboot boot`** 从 RAM 临时启动，**不会写入任何分区**：

```sh
fastboot devices
fastboot boot boot.img
```

- 按阶段观察：UEFI 启动 → GOP 画面 → `UNIXNU:` 菜单 → `DARWINBOOT:` 加载 → `serial=3` / `vc-text=1` 内核日志。
- 若卡死或黑屏，长按电源键重启回 Fastboot 或 Android 即可完整恢复；极端情况使用你的 9008 救砖包恢复。

## 2. 若需挂载持久化 macOS 根卷（Stage 2）

**绝对不要直接覆盖 Android 的 `userdata`**，否则会丢失安卓数据。如需保留双系统：

1. 离线完整备份 `userdata`、`metadata`、`boot`、`vendor_boot`、`dtbo`、`abl`、`xbl`；
2. 核实 `board.toml [userdata]` 里的 `first_lba` / `last_lba` / `lba_bytes` 与本机实时 GPT 完全一致；
3. 使用 UniXNU 官方 [dual-system-partition](https://unixnu.com/porting/dual-system-partition) 工具从 `userdata` 尾部切出独立 `unixnu` 分区，并先验证 Android 仍能正常进入桌面。

## 3. GitHub Actions 私有 Secret 清单

在私有 Fork 的 **Settings → Secrets and variables → Actions** 中按需配置：

| Secret 名称 | 是否必填 | 用途 |
| --- | --- | --- |
| `NT01_UEFI_IMG_URL` | `firmware` / `full` 必填 | 原厂 `uefi.img` 的临时私密 HTTPS 下载地址（日志自动打码） |
| `NT01_VENDOR_BOOT_IMG_URL` | `full` 生成 `boot.img` 必填 | 原厂 `vendor_boot.img` 的临时私密 HTTPS 下载地址 |
| `UNIXNU_UNIQUE_CHIP_ID` | 可选（默认 `00000001`） | 8 位十六进制设备平台种子 |
| `UNIXNU_LAB_PASSWORD` | 可选（默认 `password`） | 首次创建 macOS Data 种子时的管理员密码 |
