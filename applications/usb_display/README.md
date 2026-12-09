# Linux USB 副屏

在 D1s 应用列表打开「USB 副屏」。在 Linux 电脑上打开 **EPASS_DISPLAY** 光盘，双击 **epass-cast**，按桌面提示确认屏幕共享。第一帧到达后，ePass 会从等待提示切换到桌面画面。可通过桌面的屏幕共享指示器结束共享。

默认由桌面门户创建扩展屏，共享时在桌面确认。KDE 通过 kscreen-doctor 将新建的输出设为 720×1280、60 Hz。横放时用 `--rotate left` 或 `right`，KDE 的新输出会设为 1280×720。其他桌面可手动选择对应模式。镜像已有屏幕用 `--source monitor`，X11 桌面可用 `--source x11`。默认使用 VA-API，NVIDIA 用 `--encoder nv`，软件编码用 `--encoder cpu`。

投屏时，上下滑动触摸条会作为标准 USB 鼠标滚轮发送到电脑，指针所在窗口接收滚动。触摸条的轻触和长按均忽略。要退出副屏模式，短按机身实体键，在 5 秒内再短按一次确认，超时自动返回。

取消共享、关闭电脑客户端或拔线后，ePass 回到等待页，可再次双击开始。客户端异常消失时，设备在约 15 秒后回收旧会话。

光盘上的客户端是构建机 CPU 架构的 musl 静态 C 程序，内含 libusb 和 D-Bus 客户端。编码子进程使用桌面发行版的 GStreamer 和 GPU 驱动。Debian/Ubuntu 需要 `gstreamer1.0-tools gstreamer1.0-pipewire gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-plugins-bad`，KDE 自动设置分辨率还需要 `kscreen-doctor` 和 `jq`。可用 `gst-inspect-1.0 vah265enc` 和 `gst-inspect-1.0 vapostproc` 检查默认硬编路径。

USB 权限不足时，客户端通过系统授权窗口请求仅向当前用户开放本次连接的设备节点，需要主机有 polkit 认证代理、pkexec 和 setfacl。也可安装盘中的 udev 规则并重新连接，方便以后直接启动。

```sh
sudo install -m 644 70-epass-display.rules /etc/udev/rules.d/
sudo udevadm control --reload-rules
```

```sh
./epass-cast --source test --frames 600
```

两端按访问单元传输。每条消息含独立的 8 字节 bulk OUT 头（4 字节标签、32 位小端长度），随后是单独提交的负载。CFG1 携带 hvcC，HEV1 携带单 slice、无 B 帧的 8-bit HEVC hvc1 访问单元，PING 在等待授权及桌面静止时保持连接，END1 结束。设备在 bulk IN 返回成功翻页的 32 位小端帧数。

在 Linux 源码目录运行 `sh linux/build.sh /tmp/epass-cast` 可单独构建客户端。需要 musl-gcc、Meson、Ninja、make、pkg-config、Linux UAPI 头、xxd 和 curl。首次构建下载并校验 libdbus 和 libusb 源码，后续使用本机缓存。设备构建会把生成的主机程序放入 ISO。D1s 内核启用模块卸载，驱动盘由 `usb_f_mass_storage.ko` 提供，进入应用时加载，退出拆除 gadget 后卸载。
