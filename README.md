# 电子通行证 系统附加程序。

## 原生应用开发

SDK 提供 `epass-app` 和 `epass-game` 两个 pkg-config 模块。普通应用可从 [Hello 示例](examples/hello/main.c) 和[清单](examples/hello/appconfig.json)起步。先载入已重定位的 SDK 环境，再在 `examples/hello` 下运行以下命令。

```bash
mkdir -p build/hello
cp appconfig.json build/hello/
"$CC" -O2 main.c -o build/hello/hello $(pkg-config --cflags --libs epass-app)
epntool package pack build/hello --feed dist
```

应用接口见 [epass/app.h](applications/common/app/epass/app.h)。`epass_run` 负责前台界面、导航事件和退出清理，指定 `on_frame` 可直接绘制 RGB565。需要独立控制图层时参考视频播放器的 `epass_init` 和 `epass_running`。开发新应用请生成自己的 UUID，持久化设置按 UUID 存放。

## USB 蓝牙适配器

D1s 应用合集通过 `usb_ble` 目标构建[蓝牙适配器](applications/usb_ble/README.md)，随 `applications` 组件安装。该后台应用仅在「设置 → 连接与设备 → USB 模式」中显示。其他 USB 插件可复用[控制权交接接口](applications/common/usb_plugin/usb_plugin.h)。

## 视频音频

视频播放器支持 `--stream-v1 DATA_FD CTRL_FD`。父应用准备稀疏 MP4 和共享进度，格式见 [stream.h](applications/common/app/epass/stream.h)。解码前等待各轨样本数据就绪，长按菜单默认选择退出。普通文件仍可定位、旋转和循环播放。

`video_player` 通过 srgnvdec 的 playback 接口播放 MP4 AAC-LC 音轨，默认使用
声卡 0、设备 0，按 PCM 实际播放位置同步视频帧 PTS。暂停、关键帧跳转、
旋转和循环播放同步处理音轨；没有音轨、音轨不支持或声卡故障时继续无声播放。
D1s 构建需启用 `BR2_PACKAGE_SRGNVDEC_AAC`；音频解码依赖 FAAD2 和 TinyALSA。
音量沿用系统 mixer 设置。

## 音乐播放器

在文件管理器打开 MP3、WAV 或 FLAC，即可从选中的文件开始，按文件名顺序播放同目录歌曲。最后一首结束后停止，手动切歌可以首尾循环。播放页沿用系统的深色和浅色主题。

轻触或长按打开右上角播放菜单，上下滑动选择，轻触执行，长按返回。菜单可以暂停或继续、切换上一首或下一首、从播放列表选曲、以 10 秒为单位跳转、查看完整歌词或退出。四键设备使用上、下、确认和返回键。

选择「音量」后，上滑增大、下滑减小，每步 5%，调整时即可试听。轻触保存，长按恢复进入调节前的音量。播放器会在切歌和下次打开时沿用已确认的音量。

同名 `.lrc` 可以提供同步歌词，例如 `海边.mp3` 搭配 `海边.lrc`。播放器也读取 MP3 的 ID3 标签、FLAC 的曲目信息和内嵌图片，以及 WAV 的 INFO、ID3 标签。封面可使用内嵌 JPEG/PNG，也可在同一目录放入同名图片或 `cover.jpg`、`folder.jpg`、`front.jpg` 等专辑图片。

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
