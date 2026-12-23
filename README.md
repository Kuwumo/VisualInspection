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

程序入口位于 `src/main.cpp`。基础模块位于 `src/VIBase/`，核心模块位于 `src/VICore/`，协议模块位于 `src/VIProtocol/`，日志模块位于 `src/VILog/`，各自管理公开头文件、实现和 CMake 配置。主程序链接已启用的模块，日志模块使用 spdlog。启用 VICore 后，程序监听 `127.0.0.1:7777`。`main` 收到 TCP 数据后交给 `VIProtocol` 解析，协议层再调用 `VICore`。

`VISUALINSPECTION_BUILD_VIBASE`、`VISUALINSPECTION_BUILD_VICORE` 和 `VISUALINSPECTION_BUILD_VILOG` 默认均为 `ON`。VICore 内部依赖 VIBase 动态库，启用 VICore 时会自动构建 VIBase。例如，以下配置构建主程序、`VIBase` 和 `VICore`。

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

## VICore 运行时接口

VICore 动态库导出 `vi::core::VICore`。`version()` 返回版本。构造实例后可管理工程、任务、节点、变量和执行。协议层和测试只通过该公开接口访问 Runtime。

```cpp
#include "VICore/VICore.h"

const char* version = vi::core::VICore::version();
vi::core::VICore core;
```

启用 VICore 和 `BUILD_TESTING` 后，可用 `ctest --test-dir build -C Release --output-on-failure` 验证公开接口、协议解析及内部模块。TCP 指令格式见 [SW-002](docs/features/SW-002-TCP指令服务.md)。

### VICore 内部变量管理

通过 `VIVariant::isProjectVariable()` 和 `isTaskVariable()` 查询变量来源。`taskId()` 返回所属任务的字符串 ID，非任务变量返回空字符串。`id()` 仍是变量自身的数字 ID。工程内的任务沿用工程中的任务 ID，独立任务默认生成 UUID v4。

变量改名和赋值保留目标变量的归属。默认槽位、独立副本和数组子元素没有工程或任务归属。绑定时还会核对所属变量表，即使两个工程内的任务 ID 和变量 ID 相同，也不能跨工程绑定。

`VIProjectRuntime::variables()` 管理工程共享变量，`VITask::variables()` 管理任务变量，`VITask::nodeVariables(nodeId)` 独立管理节点变量。节点输入私有，同任务下游节点可只读引用上游输出。每个作用域内名称非空且唯一，ID 从 1 开始递增。可以用 `find(id)` 或 `find(name)` 查询，找不到时返回 `nullptr`。`list()` 按创建顺序返回只读指针。

[`.vipro` 工程文件](docs/VIProjectStorage.md) 从 v5 起保存节点配置和输入输出绑定，v6 增加节点输入默认值和旧布局标记。v7 增加工程 UUID、作者、创建和修改时间、备注，允许同名。v8 将任务 UUID 和显示名分开，支持同名任务。v9 分别保存初始值和当前值。v10 分离节点作用域。v4～v9 工程只读打开，保存时升级至 v10。旧版程序无法读取升级后的文件。缺少工厂时可通过 `VICore::missingNodes()` 查询，节点定义及配置仍可保存。

节点插件 API 已升至 v2。自定义 DLL 需使用新头文件重新编译，输入通过 `const VIVariant*` 访问。

[VIPR v10 变量持久化](docs/features/SW-001-工程存储.md) 将普通变量、临时变量及节点自动变量的初始值和当前值分别保存。空闲时保存工程，重开后恢复已保存的当前值。`setValue()` 只修改当前值，`setInitialValue()` 只修改初始值，`variable.reset` 将初始值复制到当前值。

```cpp
// 在 VICore 内部使用，project 是当前 VIProjectRuntime，创建任务后用返回的 UUID 访问任务。
auto& shared = project.variables();
const auto taskId = project.createTask("inspect");
auto& task = project.task(taskId);
auto& count = shared.create("count", VITypeId::Int32, std::int32_t{0});
auto& threshold = task.variables().create("threshold", VITypeId::Double, 0.8);
task.bindOutput("check", 0, &count);
task.bindInput("check", 0, &threshold);
shared.rename(count.id(), "accepted");
shared.setValue(count.id(), std::int32_t{10});
task.variables().remove(threshold.id());
```

`create()` 支持 `VITypeId` 中除 `Custom` 外的类型。标量值使用对应宽度的 C++ 类型，字符串使用 `std::string`，结构体使用 `VIComplexVariant::Bytes`，数组通过移动 `VIArrayVariant::Elements` 传入。枚举使用 `VIVariableManager::EnumOptions` 指定别名列表、数值列表和选中下标，省略时只有一个值为 0 的选项。

在控制线程上、任务空闲时编辑变量。改名和赋值保留变量对象地址，载荷地址可能改变。

任务的输入和输出只能绑定本任务或所属工程变量表中的顶层对象。独立任务只能使用自己的变量。外部对象、其他任务的私有变量、其他工程的变量及数组子元素，即使 ID 和名称相同也会被拒绝。绑定失败时抛出 `std::invalid_argument` 并保留原绑定。传入 `nullptr` 解除绑定，或删除已绑定变量，相关槽位会恢复各自的 `Unknown` 变量。

## VILog 使用

将 `src/VILog/vilog.conf` 复制到程序的工作目录，并在业务入口创建一个供各线程共用的日志实例。同一个日志文件由一个实例管理滚动。启用 TCP 服务时，`main` 创建该实例并注入 VIBase、VICore 和协议层。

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

## 项目许可

VisualInspection 的自有代码和文档采用 [MIT + NO CLAUDE License（MITNC-1.0）](LICENSE)，SPDX 标识为 `LicenseRef-MITNC-1.0`。该许可证允许一般商业使用，对 Anthropic 及许可证界定的相关方设有限制。具体授权范围以 [LICENSE](LICENSE) 为准。

第三方依赖保留各自的许可证。发行包中的许可文件位于 `licenses/` 目录。

## JSON 依赖

TCP 请求、回复和工具箱槽位统一使用 [nlohmann/json v3.12.0](https://github.com/nlohmann/json/releases/tag/v3.12.0)。单头文件和 MIT 许可证位于 deps/nlohmann，构建无需联网。CMake 目标为 nlohmann_json::nlohmann_json。读取外部 JSON 时使用 src/VIBase/VIJson.h 中的 vi::json::parse，以拒绝重复键、BOM、原始 NUL 和超过 128 层的嵌套。序列化使用 dump()，客户端按字段名读取对象。

## 软件配置与工具箱

[SW-003 软件配置](docs/features/SW-003-软件配置.md) 将系统设置、变量类型和工具箱划分为独立功能。工具箱管理分组、节点、槽位及插件映射。

新部署使用可执行文件旁的 `software.viconf`。仅在新文件不存在时回退到 `toolbox.viconf`。两个文件并存时不合并，启动输出实际使用的路径。缺失、损坏或版本不匹配会导致启动失败。默认监听 127.0.0.1:7777，工程目录 projects 和日志配置 vilog.conf 相对于工作目录解析。

构建先在构建目录生成默认数据库，再部署到程序旁。已修改的配置会保留。如果仅有自定义旧文件，继续使用旧文件。升级时不要直接覆盖已有配置，迁移到新文件名时先备份并核对 Runtime 版本。可用 `-DVISUALINSPECTION_DIST_DIR=<输出根目录>` 为并行联调指定独立输出位置。

默认软件配置声明 17 种变量类型，工具箱包含[系统工具／文本工具](docs/features/SW-004-系统工具-文本工具.md)。Windows 构建将 `VIText.dll` 放入程序旁的 `Tools/System/`。查询 `node.types` 不加载插件，创建或恢复节点时按需加载。未指定 DLL 的工具仍使用宿主注册的工厂。详见[插件接入](docs/features/SW-005-工具箱动态库插件管理.md)、[存储格式](docs/VISoftwareConfigStorage.md)和[协议示例](docs/features/SW-002-TCP指令服务.md)。
