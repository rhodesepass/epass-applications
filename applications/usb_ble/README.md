# 蓝牙适配器

这是 D1s 的后台 USB 插件。包 ID 为 `usb_ble`，USB 模式 ID 为 `ble`。应用沿用原有 [UUID 和入口](appconfig.json)，可以直接更新已安装的版本。仅依赖系统提供的 USB 服务与内核接口，构建时无需检出 USB 服务仓库。

## 构建与安装

在应用仓库根目录运行以下命令。在 Linux 主机上先构建独立测试，模拟 USB 端点、HCI、设备目录和服务端套接字。测试覆盖全速和高速描述符、命令、事件、ACL 分片、反压、兼容开关、独占交接和异常退出。

```sh
cmake -S applications/usb_ble -B build/ble-host -DBUILD_TESTING=ON
cmake --build build/ble-host --parallel 16
ctest --test-dir build/ble-host --output-on-failure
```

应用合集在 `EPASS_PLATFORM=d1s` 时自动登记此目标。Buildroot 的 `epass_applications` 配方把可执行文件和清单安装到 `/app/usb_ble`，制镜时将它们打成可选应用。也可以使用已重定位的 D1s SDK 单独制包。将 `SDK` 设为 SDK 根目录，更新已安装的包时使用高于现有包的修订号。

```sh
. "$SDK/environment-setup"
cmake -S applications/usb_ble -B build/ble-d1s \
  -DCMAKE_TOOLCHAIN_FILE="$SDK/share/buildroot/toolchainfile.cmake" -DBUILD_TESTING=OFF
cmake --build build/ble-d1s --parallel 16
cmake --install build/ble-d1s --prefix "$PWD/build/ble-stage" --component applications --strip
epntool package pack build/ble-stage/usb_ble --feed build/ble-feed --revision 1
```

通行证需使用支持 SPI op 10 的 C3 固件、提供 `/dev/epass-bmc-hci` 的内核，以及支持 USB 插件的主界面和 USB 服务。选择「设置 → 连接与设备 → USB 模式 → 管理 APP」，在开发机执行 `epntool package install usb_ble --feed build/ble-feed --scope app`。安装到系统盘后，连接电脑且 HCI 节点可用时，「USB 模式」中显示「蓝牙适配器」。退出该模式后可用 `epntool package remove usb_ble --scope app` 卸载。

## 使用与联调

关闭飞行模式，断开手机蓝牙和蓝牙键鼠，等固件更新完成，再选择「设置 → 连接与设备 → USB 模式 → 蓝牙适配器」。接管期间，手机蓝牙管理、擦身通信和本地 BLE 输入暂停，USB 管理连接断开。切换到其他 USB 模式或拔线后恢复。下次连接仍使用原首选项。

Linux 电脑用 `lsusb -t` 检查 `btusb`，再在 `bluetoothctl` 中用 `list` 和 `select <地址>` 选中新出现的控制器，依次执行 `power on`、`scan le` 和 `scan off`。另用已知外设验证 GATT 读写和断开重连。通行证本地终端可用 `usbaioctl status` 检查交接状态。`func=ble` 与 `plugin=1` 表示插件持有 USB，主机配置和控制器初始化可能仍在进行。

## 实现

- 主界面在包目录执行 `./usb_ble --usb`。[入口](src/ble_main.c)通过[插件客户端](../common/usb_plugin/usb_plugin.h)持有独占锁，收到 `acquire ble` 的成功应答后才创建 [USB Gadget](src/gadget.c)。退出时先解绑 UDC，再回收线程、关闭控制器、卸载 FunctionFS，最后释放锁。
- 设备和接口类均为 `e0/01/01`，开发用 USB ID 为 `1d6b:0207`。[HCI 转发](src/ble_module.c)按 [Bluetooth USB HCI 传输规范](https://www.bluetooth.com/wp-content/uploads/Files/Specification/HTML/Core-61/out/en/host-controller-interface/usb-transport-layer.html)把命令、事件、ACL 映射到 EP0、中断 IN 和双向 Bulk 端点。只提供 BLE 数据接口，无 SCO 或经典蓝牙。
- 收到 FunctionFS `ENABLE` 后独占打开 HCI 节点。D1s 转换 USB 和 H4 帧。默认使用标准 BLE，兼容性实验可在通行证本地终端进入应用目录，执行 `EPASS_HCI_COMPAT=1 ./usb_ble --usb`。插件在首次收发前请求 C3 开启兼容应答，仅对本进程有效。Windows 兼容性仍待实测。
- 主机 10 秒内未配置、控制器拒绝接管、报文异常或传输持续受阻时退出。`DISABLE` 和 `UNBIND` 立即结束会话。单纯挂起或停帧时结合外电状态确认拔线，保留期间持续读取 HCI 节点以续租。
