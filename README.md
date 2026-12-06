# narcissus

[中文](README_zh.md)

A native Minecraft Java launcher built with C++ and Qt Quick. An uncluttered interface keeps the focus on your game library, with open layouts and carefully aligned controls.

## Features

- Home, library, tasks, and settings in one native interface.
- Light and dark themes, or follow your system appearance.
- English and Chinese, switchable without restarting.
- Your choice of game directory, with preferences saved locally.
- First-run setup with an explicit sound preference.
- Bundled SVG icons from IconMCP.
- Custom titlebar with native window dragging, resizing, and window controls.
- A plain Noto Serif wordmark, with the font bundled locally.
- Local task history with measured progress, cancellation, and interrupted-session recovery.
- Portable profiles with `--portable`, or an explicit local profile with `--data-dir`.
- Local diagnostic logs with credential redaction and bounded rotation.
- Find and select installed Java runtimes, or install verified Temurin JREs locally without changing system Java.
- Resumable, checksum-verified runtime downloads with cancellation and actual source details.
- Safe ZIP and tar/gzip extraction with bounded limits and atomic publication.

## Build

```powershell
$env:PATH = 'C:/Qt/Tools/CMake_64/bin;C:/Qt/Tools/mingw1510_64/bin;C:/Qt/Tools/Ninja;C:/Qt/6.12.1/mingw_64/bin;' + $env:PATH
cmake --preset debug -DCMAKE_PREFIX_PATH=C:/Qt/6.12.1/mingw_64 -DCMAKE_CXX_COMPILER=C:/Qt/Tools/mingw1510_64/bin/g++.exe
cmake --build --preset debug --parallel 4
./build/debug/bin/narcissus.exe
```

## License

Code: GNU GPL v3.0 only; third-party licenses (including the font’s SIL OFL) are in `THIRD_PARTY_NOTICES`.
