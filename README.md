# 电子通行证 系统附加程序。

## 系统维护

Buildroot 使用 `-DEPASS_PLATFORM=d1s` 选择 eprv 版系统维护，安装入口为
`/app/system_maintenance/system_maintenance`。启动信息读取当前设备树型号和内核启动参数。
eprv 版移除了接口与扩展 Overlay、启动配置写入和 SD 启动维护入口，保留 FIDO 令牌管理、
SD 数据卡格式化、恢复出厂设置和重启。SD 数据卡格式化要求系统从 NAND 启动。

## 视频音频

`video_player` 通过 srgnvdec 的 playback 接口播放 MP4 AAC-LC 音轨，默认使用
声卡 0、设备 0，按 PCM 实际播放位置同步视频帧 PTS。暂停、关键帧跳转、
旋转和循环播放同步处理音轨；没有音轨、音轨不支持或声卡故障时继续无声播放。
D1s 构建需启用 `BR2_PACKAGE_SRGNVDEC_AAC`；音频解码依赖 FAAD2 和 TinyALSA。
音量沿用系统 mixer 设置。

## 输入 HAL

应用统一使用 `HAL_KEY_UP`、`HAL_KEY_DOWN`、`HAL_KEY_CONFIRM` 和
`HAL_KEY_CANCEL` 表示上、下、确认和取消。原有四按键 1/2/3/4 依次对应这四种
语义，旧名称 `HAL_KEY_1`～`HAL_KEY_4` 保留为兼容别名。

CH32 slider 的坐标递增方向为向下；滑动每累计满量程的 160/1023 产生一步导航。
静止轻触 30～350 ms 后抬手产生确认，静止长按达到 600 ms 产生取消。
触点离起点移动达到满量程的 32/1023 后，本次手势不再触发轻触或长按。
遇到多触点、无效坐标、手势取消或输入丢帧时，抑制本次手势直到抬手。
电源键不属于导航输入 HAL。

应用通过 `hal_input_has_slider()` 判断已接入的 slider，存在时显示滑动、轻触、
长按提示，否则保留四按键说明；两种设备同时存在时优先显示 slider 提示。

与主程序一致，可用 `EPASS_TOUCH_INVERT=1` 反转 slider 方向。初始化或丢帧恢复时
已经按住的输入需要先释放再操作，避免切换应用时手势穿透。支持设备热插拔，
同一 slider 上的兼容键码不会再重复产生导航事件。

`input_gestures` 和 `input_evdev` 是 CTest 回归项；可单独构建 `input_monitor`
目标，在板端运行 `input_monitor 30` 打印 30 秒内的语义事件。
