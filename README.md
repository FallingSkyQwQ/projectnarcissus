### narcissus

A native Minecraft Java launcher in C++20 and Qt Quick. / 使用 C++20 与 Qt Quick 的原生 Minecraft Java 启动器。

**Stage 1 — scaffold only. / 阶段 1：工程骨架。** No game installation, authentication, launch, downloads, or audio playback yet. / 尚未实现游戏安装、认证、启动、下载或音频播放。

#### Highlights / 当前能力

- **Shell / 界面：** Home, library, tasks, and settings; genuine empty models, open layouts, bundled IconMCP SVGs. / 首页、实例库、任务与设置；真实空模型、开放排版、本地图标。
- **Preferences / 偏好：** Live English/Chinese switching, system/light/dark themes, game directory, persisted first-run state, explicit sound opt-in. Sound is a saved preference only. / 即时中英切换、系统/浅色/深色主题、游戏目录、首次设置与声音主动选择；声音目前仅保存偏好。
- **Tests / 测试：** Headless Qt Test and bounded offscreen QML smoke; Windows CI build artifacts, no release workflow. / 无界面 Qt Test、有时限的离屏 QML 启动测试与 Windows CI 构建产物；无发布工作流。

#### Architecture / 架构

- `narcissus_domain`: small Qt-free settings and domain records. / 不依赖 Qt 的设置与领域记录。
- `narcissus_qt`: atomic JSON preferences, controllers and list models. / 原子 JSON 偏好、控制器与列表模型。
- `narcissus`: QML shell and embedded translation/icon resources. / QML 界面及内嵌翻译、图标资源。

#### Development / 开发

Requires CMake 3.24+, Ninja, Qt **6.12.1** (Core, Gui, Qml, Quick, QuickControls2, QuickDialogs2, Svg, Test, LinguistTools) and a matching C++20 compiler; Windows uses MinGW **15.1**. / 需要 CMake 3.24+、Ninja、Qt **6.12.1** 及匹配的 C++20 编译器；Windows 使用 MinGW **15.1**。

PowerShell; replace the SDK paths for your machine. Presets contain no machine-specific paths. / PowerShell 示例；替换为本机 SDK 路径，预设不含机器专属路径。

```powershell
$env:CMAKE_PREFIX_PATH = '<Qt SDK>/6.12.1/mingw_64'
$env:PATH = '<MinGW 15.1>/bin;<Ninja>;' + $env:CMAKE_PREFIX_PATH + '/bin;' + $env:PATH
cmake --preset debug -DCMAKE_CXX_COMPILER=g++
cmake --build --preset debug --parallel 2
ctest --preset debug
./build/debug/bin/narcissus.exe
./build/debug/bin/narcissus.exe --smoke-test
cmake --install build/debug --prefix build/staged
```

`CMAKE_PREFIX_PATH` may instead be passed on the configure command line. `CXX` may select a compiler before the first configure. / 也可通过配置命令传入 `CMAKE_PREFIX_PATH`，或在首次配置前用 `CXX` 选择编译器。

A Qt-free domain-only build: / 无 Qt 的领域库构建：

```sh
cmake -S . -B build/domain -G Ninja -DNARCISSUS_BUILD_APP=OFF -DBUILD_TESTING=OFF
cmake --build build/domain
```

Settings use `QStandardPaths::AppLocalDataLocation`; smoke tests use an isolated temporary profile and exit after about 1.2 seconds, failing on QML root creation errors. / 设置存于 Qt 标准本地数据目录；启动测试使用隔离临时目录，约 1.2 秒退出，根 QML 创建失败时返回非零。

Runtime deployment must be tested on a clean target machine. Automated smoke is not visual, accessibility, audio, or hardware acceptance. / 运行包仍须在干净目标机器验证；自动启动测试不代表视觉、无障碍、音频或硬件验收。

#### License / 许可

Original code: **GPL-3.0-only**, see `LICENSE`. IconMCP SVGs remain **MIT**, Copyright (c) 2026 UI8; exact notice and acquisition source are in `THIRD_PARTY_NOTICES`. Qt retains its own licensing. / 原创代码采用 **GPL-3.0-only**；IconMCP SVG 保持 **MIT**（2026 UI8），完整声明见 `THIRD_PARTY_NOTICES`；Qt 保留自身许可。
