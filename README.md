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

程序入口位于 `src/main.cpp`。基础模块位于 `src/VIBase/`，核心模块位于 `src/VICore/`，日志模块位于 `src/VILog/`，各自管理公开头文件、实现和 CMake 配置。主程序链接已启用的模块，日志模块使用 spdlog。

`VISUALINSPECTION_BUILD_VIBASE`、`VISUALINSPECTION_BUILD_VICORE` 和 `VISUALINSPECTION_BUILD_VILOG` 默认均为 `ON`，可分别设为 `OFF`。例如，以下配置构建主程序、`VIBase` 和 `VICore`。

```sh
cmake -S . -B build -DVISUALINSPECTION_BUILD_VIBASE=ON -DVISUALINSPECTION_BUILD_VICORE=ON -DVISUALINSPECTION_BUILD_VILOG=OFF
cmake --build build --config Release
```

Release 可执行文件生成在 `dist/release/`，Debug 可执行文件生成在 `dist/debug/`。将上述命令中的 `Release` 换成 `Debug` 即可构建调试版。要运行发布版，Windows 下执行 `.\dist\release\VisualInspection.exe`，Linux 和 macOS 下执行 `./dist/release/VisualInspection`。

各模块的动态库与对应配置的可执行文件同目录。在 Windows 上，启用 VILog 时，spdlog DLL 也位于该目录。各模块的导入库位于对应的构建子目录。

## VIBase 变量和运行时节点

使用变量或运行时节点时，包含 `VIBase/VIVariant.h` 和 `VIBase/VINode.h`。这些类型使用 `vi::core` 命名空间。构建后可单独安装 DLL、导入库和公开头文件。

```sh
cmake --build build --config Release --target VIBase
cmake --install build --config Release --component VIBase --prefix sdk
```

节点项目将 SDK 安装目录传给 `CMAKE_PREFIX_PATH`，并链接以下 CMake 目标。

```cmake
find_package(VIBase CONFIG REQUIRED)
target_link_libraries(MyNode PRIVATE VIBase::VIBase)
```

节点类继承 `vi::core::VINode` 并实现其生命周期方法。运行时需要让系统能够找到 `VIBase.dll`。宿主、节点 DLL 和 VIBase 需使用兼容的编译器、架构、C++ 运行库和构建配置。输入、输出和节点参数的指针由绑定方管理生命周期。节点 DLL 如需向宿主提供节点对象，应同时提供创建和销毁入口，让对象在创建它的模块内销毁。

## VICore 工程管理

`VIProjectManager` 管理一个当前工程。新建、改名和节点编辑先作用于内存。首次保存时将 `.vipro` 路径传给 `saveProject(path)`，后续可用 `saveProject()` 保存到当前路径。每个 `.vipro` 文件是一个 SQLite3 数据库，工程信息和按顺序排列的节点在同一个事务中提交。

```cpp
#include "VICore/VIProjectManager.h"

void createInspectionProject() {
    vi::core::VIProjectManager manager;
    manager.createProject("Inspection");
    manager.addNode({"capture", "Camera", "source"});
    manager.saveProject("inspection.vipro");
    manager.closeProject();

    manager.openProject("inspection.vipro");
    manager.updateNode({"capture", "Line camera", "source"});
    manager.saveProject();
}
```

节点通过唯一 ID 添加、修改和删除。`currentProject()` 可查看当前工程，`hasUnsavedChanges()` 可用于提示保存。有未保存修改时，先保存或调用 `closeProject(true)` 放弃修改，再切换工程。

启用 VICore 时，CMake 使用 C 编译器构建 `deps/sqlite3/` 内的 SQLite3 源码，并将其静态链接到 VICore。

## VILog 使用

将 `src/VILog/vilog.conf` 复制到程序的工作目录，并在业务入口创建一个供各线程共用的日志实例。同一个日志文件由一个实例管理滚动。

```cpp
#include "VILog/VILogger.h"

void run() {
    vi::log::VILogger logger("vilog.conf");
    VI_LOG_INFO(logger, "检测服务已启动");
}
```

| 配置项 | 默认值 | 说明 |
| --- | --- | --- |
| `level` | `info` | 最低日志级别，可设为 `trace`、`debug`、`info`、`warn`、`err` 或 `critical` |
| `console` | `true` | 是否输出到终端 |
| `file` | `logs/visualinspection.log` | 日志路径，相对路径以配置文件所在目录为基准 |
| `directory_roll` | `off` | 按日志产生时的本地时间分目录，`day` 按天，`hour` 按小时，`off` 直接使用 `file` |
| `max_bytes` | `5M` | 文件滚动阈值，支持纯数字字节数或带单位的正整数，如 `512KB`、`5M`、`1GB`。单位支持 `B`、`K/KB`、`M/MB`、`G/GB`，大小写均可，按 1024 进位 |
| `max_files` | `3` | 每个目录内保留的滚动备份数量，另有一个当前日志文件 |

示例配置启用了 `directory_roll=day`，例如写到 `logs/2026-12-08/visualinspection.log`。设为 `hour` 时，例如写到 `logs/2026-12-08/14/visualinspection.log`。每个时间目录内继续按 `max_bytes` 滚动文件。

各级别分别使用 `VI_LOG_TRACE`、`VI_LOG_DEBUG`、`VI_LOG_INFO`、`VI_LOG_WARN`、`VI_LOG_ERROR` 和 `VI_LOG_CRITICAL`。日志包含本地时间、级别、调用线程 ID、源文件名和行号。后台线程写入 `err` 和 `critical` 后立即刷新。异步队列满时调用方等待可用空间，实例销毁时写完已入队的消息。

配置每秒检查一次。初始化失败会抛出异常。运行期间遇到无效配置或无法打开新日志文件时，当前配置继续生效，错误输出到标准错误流。

本项目采用 MIT 许可证，全文见 LICENSE。
