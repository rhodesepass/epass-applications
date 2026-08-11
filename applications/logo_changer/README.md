# 开机 Logo 更换（logo_changer）

在设备上直接替换 U-Boot 开机静态 Logo 的应用，**换图不需要重刷固件**。

## 使用

1. 把 PNG/JPG 图片放到设备的 `/dispimg` 或 `/sd`；
2. 应用列表 → 打开「开机Logo更换」→ 选择图片 → 确定；
3. 写入成功后可一键重启，开机即显示新 Logo。

以后换图：传图 → 应用里再换一次 → 重启。

## 工作原理

- 扫描 boot 分区（MTD label `boot`），解析其中的 FIT 镜像，定位
  `/images/logo-hsd`、`/images/logo-boe`、`/images/logo-laowu` 三个节点的 `data` 槽位；
- 图片经 stb_image 解码后等比缩放 + 黑边适配到 360x640，转 RGB565 并 gzip；
- 在槽位内**等长替换**（不足补零），写回前先整块读、写后读回校验，失败即拒绝，不会写坏 boot；
- 槽位长度从 FIT 动态读取，配合 buildroot 侧"固定槽位"改动（见配套 PR）可容纳 ≤224KB 的压缩图。

## 注意

- 目前只处理 360x640 屏幕的 logo 节点（hsd/boe/laowu），720 高清屏未覆盖；
- 图片 gzip 后需不超过槽位长度（默认 224KB），超出会提示换图；
- 仅作为系统级工具使用，请确保理解 MTD 写入风险。
