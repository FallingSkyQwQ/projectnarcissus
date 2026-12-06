# narcissus

[English](README.md)

使用 C++ 与 Qt Quick 构建的原生 Minecraft Java 启动器。开放的布局、整齐的排版和简洁的操作，让界面围绕你的游戏空间展开。

## 功能

- 首页、实例库、任务与设置，统一的原生界面。
- 浅色、深色主题，也可跟随系统外观。
- 中文与英文即时切换，无需重启。
- 自选游戏目录，偏好设置保存在本地。
- 首次设置中明确选择声音偏好。
- 内置 IconMCP SVG 图标。
- 自绘标题栏，保留原生拖拽、缩放与窗口控制。
- 简洁的 Noto Serif 字标，字体随应用内置。
- 本地任务历史，显示实际进度，支持取消与中断记录恢复。
- 使用 `--portable` 保存便携配置，或通过 `--data-dir` 指定本地配置目录。
- 本地诊断日志，凭据自动脱敏，日志大小与保留数量有限。
- 扫描、验证并选择已有 Java，也可安装 Temurin JRE，不修改系统 Java。
- 运行时下载支持断点恢复、校验和取消，并显示实际下载源。
- 安全解压 ZIP、tar/gzip，限制解压规模，完整验证后再发布。
- 浏览官方 Minecraft 版本目录，支持搜索及正式版、快照、早期 Alpha/Beta 筛选。
- 安装原版客户端、依赖库、资源、日志配置与兼容 Java，并验证文件完整性。
- 创建、选择和重命名隔离实例，使用自己输入的离线玩家名称。
- 启动真实 Java 客户端、查看脱敏输出并主动停止游戏；关闭启动器不会结束正在运行的游戏。
- 安装支持暂停、取消和重试，也可恢复因注册中断而尚未列出的已发布实例。

## 构建

```powershell
$env:PATH = 'C:/Qt/Tools/CMake_64/bin;C:/Qt/Tools/mingw1510_64/bin;C:/Qt/Tools/Ninja;C:/Qt/6.12.1/mingw_64/bin;' + $env:PATH
cmake --preset debug -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/mingw_64 -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1510_64/bin/g++.exe
cmake --build --preset debug --parallel 4
./build/debug/bin/narcissus.exe
```

## 许可

代码采用 GNU GPL v3.0 only；第三方许可（含字体 SIL OFL）见 `THIRD_PARTY_NOTICES`。
