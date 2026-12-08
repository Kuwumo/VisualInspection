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

程序入口位于 `src/main.cpp`。

Release 可执行文件生成在 `dist/release/`，Debug 可执行文件生成在 `dist/debug/`。将上述命令中的 `Release` 换成 `Debug` 即可构建调试版。要运行发布版，Windows 下执行 `.\dist\release\VisualInspection.exe`，Linux 和 macOS 下执行 `./dist/release/VisualInspection`。

本项目采用 MIT 许可证，全文见 LICENSE。
