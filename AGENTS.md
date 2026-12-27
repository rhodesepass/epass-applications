# epass_applications

应用源码覆盖 D1s 和 F1C，eprv 使用 D1s。修改应用安装、启动或平台接口时同步更新[工作区应用开发文档](../docs/applications.md)。

## 开发与验证

- 普通界面使用 `applications/common/app/` 的 epass_run 和 LVGL，字体走系统角色。需要独立图层时使用 hal/ 的 DRM 和 evdev 接口。
- 游戏参考 applications/classic_games，使用 epass_game 的逻辑画布、导航键和 tick 回调。业务逻辑单独写测试。
- 新应用在 applications/CMakeLists.txt 登记，提供独立 UUID、中文名称、图标、入口和安装规则。按需用 PLATFORMS 限制机型。
- 本机构建使用 `cmake -S . -B build && cmake --build build -j && ctest --test-dir build`。eprv 交叉编译使用 Buildroot 的 `make epass_applications-rebuild`，上板使用 `epntool sync-apps --only <应用名>`。F1C 的 ARM 打包使用 tools/package_app.sh。
- 检查编译警告，硬件相关行为需在设备上验证。

## 提交前检查

F1C 使用 `master`。ePass Next 开发统一使用 `dev/eprv`，保持包含 Next 主线 `eprv` 的最新提交。提交和推送前运行 `git status -sb` 核对分支，开发分支只跟踪同名远端分支。两个平台的 Buildroot 包各自锁定提交。

Git 只存放可共享的设备规格、操作说明、测试代码和复现方法。实机测试记录、调试日志、测量结果、抓包、现场截图、设备唯一标识及个人工作区绝对路径只保存在仓库外。示例使用仓库相对路径或配置变量。提交和推送前检查暂存内容、提交说明及待推送历史。
