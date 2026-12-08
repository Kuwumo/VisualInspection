# CMake 工程结构调整计划

## 目标

删除已空置的根目录 `include/`。`src/` 根目录保留主程序入口 `main.cpp`，其余项目模块按子目录管理。先建立 `VICore` 和 `VILog` 两个模块，各自构建为动态库，由 `VisualInspection` 链接。

## 目录结构

```text
VisualInspection/
├── CMakeLists.txt
├── cmake/
├── deps/
├── plan/
└── src/
    ├── main.cpp
    ├── VICore/
    │   ├── CMakeLists.txt
    │   ├── VICore.h
    │   └── VICore.cpp
    └── VILog/
        ├── CMakeLists.txt
        ├── VILogger.h
        └── VILogger.cpp
```

## 构建和导出

| 位置 | 职责 |
| --- | --- |
| 根 `CMakeLists.txt` | 加载第三方依赖配置，注册 `src/VICore` 和 `src/VILog`，让 `VisualInspection` 私有链接两个模块。保留现有发布目录和许可证打包逻辑。 |
| `src/VICore/CMakeLists.txt` | 定义 `VICore` 动态库，管理本模块源码、公开头文件的包含路径和导出设置。 |
| `src/VILog/CMakeLists.txt` | 定义 `VILog` 动态库，管理本模块源码、公开头文件的包含路径和导出设置，并由该模块私有链接 `spdlog::spdlog`。 |

- 两个库使用 CMake 的 `SHARED` 目标和 `GenerateExportHeader`。生成的导出头放在构建目录，由目标传递包含路径。Windows 下通过导出宏生成 DLL 导出符号和供主程序链接的导入库。
- 每个库先提供一个返回模块版本的导出函数，便于验证动态链接。`VICore.h` 和 `VILogger.h` 各自声明本模块接口，具体实现放进对应的 `.cpp`。
- 初始 `main()` 继续只返回 `0`。后续可通过 `VICore/VICore.h` 和 `VILog/VILogger.h` 调用模块接口，调用库的导出符号后，Windows 主程序会产生对相应 DLL 的运行时导入。
- Windows 下把两个 DLL 和现有 spdlog DLL 放在可执行文件所在的 `dist/debug/` 或 `dist/release/`，导入库留在构建目录。Linux 和 macOS 的共享库也随对应配置的可执行文件输出。

## 实施顺序

1. 新建两个模块目录和各自的 CMake、头文件及实现文件。
2. 注册两个动态库，调整主程序与 spdlog 的链接关系和发布文件路径。
3. 删除空的根 `include/` 目录，并更新 README 的工程布局和构建产物说明。
4. 重新配置工程并完成构建、导出和运行验证。

## 验收标准

- 在独立的构建目录中配置 CMake，分别构建 Windows Debug 和 Release。两个配置均生成主程序、两个模块 DLL 和对应的导入库。
- 检查两个 DLL 的导出符号，用临时验证程序调用两个库的公开函数，验证导入库和运行时 DLL 均可用。验证代码放在构建目录。
- 从各自的发布目录运行 Debug 和 Release 主程序，退出码均为 `0`。确认 spdlog DLL 和许可证文件仍随配置输出。
- 确认根 `include/` 已删除，`src/` 根目录只有 `main.cpp` 这一份文件，每个模块的源码和 CMake 配置均位于各自目录。
