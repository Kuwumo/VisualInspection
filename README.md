# VisualInspection

# 视觉检测系统

## 编写目的
闲来无事，准备写一个视觉检测系统，用于学习C++和QT 

## 编写环境
操作系统：windows11
语言：C++\QT


## C++ 项目构建

依赖 CMake 3.20 或更高版本，以及支持 C++17 的编译器。

在本目录执行以下命令构建项目。

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
```

第三方依赖放在 `deps/`，依赖查找配置放在 `cmake/`，构建中间文件位于 `build/`。

程序入口位于 `src/main.cpp`。核心模块位于 `src/VICore/`，日志模块位于 `src/VILog/`，各自管理公开头文件、实现和 CMake 配置。主程序链接已启用的模块，日志模块使用 spdlog。

`VISUALINSPECTION_BUILD_VICORE` 和 `VISUALINSPECTION_BUILD_VILOG` 默认均为 `ON`，可分别设为 `OFF`。例如，以下配置只构建主程序和 `VICore`。

```sh
cmake -S . -B build -DVISUALINSPECTION_BUILD_VICORE=ON -DVISUALINSPECTION_BUILD_VILOG=OFF
cmake --build build --config Release
```

Release 可执行文件生成在 `dist/release/`，Debug 可执行文件生成在 `dist/debug/`。将上述命令中的 `Release` 换成 `Debug` 即可构建调试版。要运行发布版，Windows 下执行 `.\dist\release\VisualInspection.exe`，Linux 和 macOS 下执行 `./dist/release/VisualInspection`。

两个模块的动态库与对应配置的可执行文件同目录。在 Windows 上，spdlog DLL 也位于该目录，两个模块的导入库 `VICore.lib` 和 `VILog.lib` 位于各模块对应的构建子目录。

本项目采用 MIT 许可证，全文见 LICENSE。
