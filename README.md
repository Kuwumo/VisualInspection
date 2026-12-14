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

`VISUALINSPECTION_BUILD_VIBASE`、`VISUALINSPECTION_BUILD_VICORE` 和 `VISUALINSPECTION_BUILD_VILOG` 默认均为 `ON`。VICore 公开链接 VIBase 动态库，启用 VICore 时会自动构建 VIBase。例如，以下配置构建主程序、`VIBase` 和 `VICore`。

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

## VICore 运行时任务

VICore 动态库仅导出 `vi::core::VICore` 类。包含 `VICore/VICore.h`，通过 `VICore::version()` 查询版本。每个实例管理一个运行时任务和一个可选的当前工程。

`VICore` 按创建顺序管理节点，使用 `VINodeArgs::id` 标识节点。每个节点的 256 个输入和 256 个输出都指向各自的 `VIUnknownVariant`，下标范围为 0 到 255。绑定工程变量后，多个槽位可以直接读写同一个对象。传入 `nullptr` 可恢复原来的空变量。

```cpp
#include "VICore/VICore.h"

// Capture 和 Inspect 是调用方实现的 VINode 派生类。
template <class Capture, class Inspect>
void inspect(vi::core::VIVariant& frame) {
    vi::core::VICore task;
    task.createNode<Capture>({"Camera", "capture"});
    task.createNode<Inspect>({"Inspection", "inspect"});
    task.bindOutput("capture", 0, &frame);
    task.bindInput("inspect", 0, &frame);
    task.runOnce();
}
```

节点由外部 DLL 创建时，使用 `task.createNode(args, create, destroy)` 传入该 DLL 的创建和销毁函数。任务持有节点和参数副本。调用方需在节点销毁前保持 DLL 已加载，并保证工程变量、预分配内存、日志和上下文在被引用期间地址有效。任务和变量绑定仅在运行时生效，不写入 `.vipro`。

创建节点时，任务绑定参数和默认槽位后立即调用节点的 `initialize()`。若初始化抛出异常，任务保留该节点。每轮运行到该节点时，仅在尚未初始化成功时重试。重试仍失败会结束此次运行并报告异常。更改变量绑定只更新指针，节点应在每轮重新读取槽位。

每个节点依次执行 `preProcess()`、`run()`、`stop()`、`postProcess()`。正常情况下节点的 `stop()` 在 `run()` 返回后调用。调用 `VICore::stop()` 主动停止任务时，节点的 `stop()` 可以与当前的 `run()` 并发执行，每次运行只调用一次。预处理成功后，即使运行或停止抛出异常也会执行后处理。

调用 `startLoop()` 开始后台循环，调用 `stop()` 停止并等待清理完成。仅需等待时调用 `wait()`。后台异常会在等待或停止时传回。任务空闲时调用 `removeNode(id)` 会先释放节点资源，再销毁节点。任务析构时自动停止并释放剩余节点。也可通过 `VICore::initialize()` 和 `VICore::release()` 手动批量初始化或释放资源。

在启用 VICore 和 `BUILD_TESTING` 的构建目录中，可用 `ctest --test-dir build -C Release --output-on-failure` 运行任务测试。

## VICore 工程管理

`VICore` 管理一个当前工程。新建、改名和节点编辑先作用于内存。首次保存时将 `.vipro` 路径传给 `saveProject(path)`，后续可用 `saveProject()` 保存到当前路径。每个 `.vipro` 文件是一个 SQLite3 数据库，工程信息和按顺序排列的节点在同一个事务中提交。

```cpp
#include "VICore/VICore.h"

void createInspectionProject() {
    vi::core::VICore manager;
    manager.createProject("Inspection");
    manager.addProjectNode({"capture", "Camera", "source"});
    manager.saveProject("inspection.vipro");
    manager.closeProject();

    manager.openProject("inspection.vipro");
    manager.updateProjectNode({"capture", "Line camera", "source"});
    manager.saveProject();
}
```

工程节点使用 `addProjectNode()`、`updateProjectNode()` 和 `removeProjectNode()` 编辑，和运行时任务中的节点分别管理。`currentProject()` 可查看当前工程，`hasUnsavedChanges()` 可用于提示保存。有未保存修改时，先保存或调用 `closeProject(true)` 放弃修改，再切换工程。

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
