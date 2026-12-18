# SW-002 TCP 指令服务与 JSON 协议 v1

状态：草案，待确认（2026-12-17）。本文定义计划，不代表端口、指令或新增接口已经实现。工程文件沿用 [SW-001](SW-001-工程存储.md) 和 [VIPR v4](../VIProjectStorage.md)。

共 55 条指令：系统 3 条、工程及元数据 13 条、任务 9 条、节点及绑定 12 条、变量 7 条、执行控制 7 条、日志 4 条。第 2–9 节给出请求、回复和字段约束；首次联调按第 10 节的顺序发送。

## 1. 目标与边界

启动 `VisualInspection` 后，`main()` 初始化服务并监听 TCP `127.0.0.1:7777`。客户端通过一条长连接管理多个工程，编辑任务、节点、变量和绑定，启动检测，读取结果，修改日志配置。断开连接不关闭工程、不停止检测；重新连接后先查 `system.status`。

建议首版只接受本机可信客户端，同一时刻只有一个控制连接，多个工程共享一个执行器。其他连接收到 `SERVER_BUSY` 后关闭。回环地址不等于身份认证；不可信多用户环境或跨机器控制需先另行设计身份验证、权限和传输加密，不能直接放开监听地址。

### 1.1 与现有代码的关系

- [main.cpp](../../src/main.cpp) 目前直接返回。拟由主程序负责网络、分帧、协议校验、路由和进程退出；不在套接字回调中操作工程对象。
- [VICore.h](../../src/VICore/VICore.h) 只导出 `VICore::version()`。[内部实现](../../src/VICore/CMakeLists.txt) 没有作为 DLL 接口导出。计划增加由 VICore 持有状态的命令入口，接收已校验的领域请求，返回值副本或结构化错误。主程序不链接第二份 `VICoreInternal`，不持有节点或变量的裸指针。
- 工程、任务、节点、变量命令分别适配 [VIProjectManager](../../src/VICore/VIProjectManager.h)、[VIProjectRuntime](../../src/VICore/VIProjectRuntime.h)、[VITask / VITaskRunner](../../src/VICore/VITask.h) 和 [VIVariableManager](../../src/VICore/VIVariableManager.h)。需补充只读快照（节点状态、绑定、临时初值）、按类型键创建节点、单节点初始化/释放/执行和异步运行记录。
- `system.*` 由宿主汇总；`log.*` 由宿主调用 [VILog](../../src/VILog/VILogger.h)。现有日志支持写消息和监视配置文件，需补充生效配置查询、更新及主动重载。日志不属于某个工程。
- 不改变 `.vipro` 格式。不传 DLL 路径、函数地址、内存地址或上下文；不开放任意文件读写、删除工程文件或修改历史日志。当前 [VINodeArgs](../../src/VIBase/VINodeArgs.h) 没有通用算法参数模型，首版不定义任意 `params` 写入节点的接口。任务没有独立显示名，任务 ID、节点 ID 和类型键不支持原地修改。

### 1.2 启动和退出

1. 启用 VICore 时构建 TCP 服务，关闭 VICore 时保留原非服务入口。启用 VILog 时提供工作目录下的 `vilog.conf`（首次部署可复制[示例](../../src/VILog/vilog.conf)，升级不覆盖）；初始化一个共享日志实例。禁用 VILog 时服务仍可启动，所有 `log.*` 返回 `NOT_SUPPORTED`。
2. 创建工程管理器、执行器和控制线程。宿主在打开任何工程前调用 `registerNodeType` 注册可信工厂及配对销毁函数。新建和恢复节点使用同一注册表并在初始化前注入可用的日志对象。没有工厂也可启动，`node.types` 返回空列表。
3. 初始化网络并独占绑定端口，开始接收请求。已启用的日志初始化失败、工厂注册失败或端口占用时，报告具体原因，逆序清理并以非零状态退出，不静默改端口。
4. 本机退出信号触发停止接入、拒绝新请求、取消等待、协作停止并回收执行器。退出不自动覆盖工程文件；对未保存工程给出本地告警，客户端应先保存。关闭连接、销毁工程及节点后，销毁日志实例以排空异步消息，最后卸载节点 DLL。日志队列可能仍引用 DLL 中的 `__FILE__`，启动失败回滚也须遵守此顺序。

## 2. 线协议

最小交互：建立 TCP 连接，发送下面第一行并补一个 LF（字节 `0A`），第二行是服务端回复。

```jsonl
{"v":1,"id":"s1","cmd":"system.ping","params":{}}
{"v":1,"id":"s1","ok":true,"result":{"pong":true}}
```

- UTF-8，无 BOM，**一个 JSON 对象一行**，发送用 LF，接收也允许 CRLF。字符串中的换行用 `\n` 转义。先按字节累积到换行再解码；半包保留、粘包逐条处理，断开时丢弃末尾残帧。空行、顶层数组、重复键和非法 UTF-8 均不执行。
- 建议每帧上限 1 MiB（1,048,576 字节，不含行尾），JSON 容器嵌套最多 128 层。请求超长立即报 `FRAME_TOO_LARGE` 并断开；查询结果过大报 `RESULT_TOO_LARGE`，不截断。写命令仅返回小型确认或标识，执行前检查回包能否容纳。首版不传图像流、不拆分大对象。
- 请求固定为 `v`（整数 `1`）、`id`（连接内唯一的 1–64 位 ASCII 字母、数字、`_` 或 `-`）、`cmd`（大小写敏感）、`params`（对象，无参数用 `{}`）。同连接最多接收 65536 个不同 ID，达到上限后新请求报 `RECONNECT_REQUIRED` 并关闭；重复 ID 报 `DUPLICATE_ID`，不再次执行。重连后不保证去重，写请求丢失回包时先查询状态再决定是否重试。
- 每个完整请求只对应一个最终回复。成功含 `v,id,ok:true,result`，失败含 `v,id,ok:false,error`，两者互斥。响应按 `id` 匹配，允许等待类请求晚于后续请求返回；同一连接上的写帧不能交错。不主动推送事件。
- 下文每个 `jsonl` 代码块按**一行请求、一行成功回复**成对列出。各对独立，假设引用的资源已存在，示例值不是内置工程或节点。除明确列出的可选项、互斥形式、可空字段外，示例所示字段均必填，不接受额外字段。数组可为空，元素结构以非空示例为准。

### 2.1 标识、顺序与文件

- `projectId`、`variableId`、`runId` 是服务端分配的正 `uint64` 规范十进制**字符串**，不含符号或前导零。工程和运行 ID 仅在本次进程有效；变量 ID 只在所属作用域唯一。未选择工程返回 `null`，不传内部哨兵 `0`。
- `taskId`、`nodeId` 和 `typeKey` 为非空 UTF-8 字符串，区分大小写。任务 ID 在工程内唯一，节点 ID 在任务内唯一。工程名、变量名和元数据键非空，节点显示名可以为空或重复。文本标识不得含 NUL。
- 凡带 `projectId` 的操作，除 `project.switch` 外均要求它等于当前工程 ID。先校验再查子对象，不隐式切换。`index` 为移动后的 **0 基**下标，必须小于当前列表长度；数据库 `position` 从 1 开始。节点输入、输出各有 256 个槽位，`slot` 为整数 0–255。
- `path` 是工作目录下 `projects/` 内的相对 `.vipro` 路径；日志 `file` 相对配置目录且限于 `logs/` 内的 `.log` 文件。协议路径用 `/`。拒绝绝对路径、盘符、`..`、控制字符和通过链接越界的路径；对已有文件和新文件的实际父目录都检查归属。响应只给相对路径。部署时由宿主准备根目录。

### 2.2 统一错误

```json
{"v":1,"id":"bad-slot","ok":false,"error":{"code":"INVALID_PARAMS","message":"输出槽位必须在 0 到 255 之间","details":{"field":"params.slot"}}}
```

```json
{"v":1,"id":null,"ok":false,"error":{"code":"INVALID_JSON","message":"无法解析请求","details":{}}}
```

无法可靠取得请求 ID 或连接级错误时 `id:null`。`message` 是供人阅读的非空说明；`details` 为对象，可选键为 `field`（字段路径）、`projectId`、`taskId`、`nodeId`、`variableId`、`typeKey`、`runId`。客户端按 `code` 分支，不匹配 C++ 异常文本。服务端记录内部原因，不回传堆栈、绝对路径或完整变量载荷。

- 连接及格式：`SERVER_BUSY`、`RECONNECT_REQUIRED`、`FRAME_TOO_LARGE`、`RESULT_TOO_LARGE`、`INVALID_JSON`、`INVALID_REQUEST`（信封不合法）、`UNSUPPORTED_VERSION`、`DUPLICATE_ID`、`UNKNOWN_COMMAND`、`INVALID_PARAMS`（含类型、范围、互斥或缺项错误）。
- 对象及文件：`NO_PROJECT`、`PROJECT_MISMATCH`、`NOT_FOUND`、`ALREADY_EXISTS`、`UNSAVED_CHANGES`、`PATH_REQUIRED`、`PATH_DENIED`、`FILE_IN_USE`、`INVALID_PROJECT`、`IO_ERROR`、`ID_EXHAUSTED`。
- 执行及配置：`BUSY`、`EMPTY_PLAN`、`MISSING_FACTORY`、`NODE_ERROR`、`INVALID_BINDING`、`RUN_FAILED`、`LOG_CONFIG_ERROR`、`NOT_SUPPORTED`、`INTERNAL_ERROR`。启动前失败按普通错误回复；已受理运行的后台异常见第 8 节。

## 3. 系统

`system.ping` 见第 2 节。`system.version` 返回协议和模块版本；禁用日志时 `logVersion:null`。`system.status` 不依赖已打开工程；`activeRunId` 仅在执行或停止过程中非空。

```jsonl
{"v":1,"id":"s2","cmd":"system.version","params":{}}
{"v":1,"id":"s2","ok":true,"result":{"protocol":1,"coreVersion":"0.0.2.0","logVersion":"0.0.1.0"}}
{"v":1,"id":"s3","cmd":"system.status","params":{}}
{"v":1,"id":"s3","ok":true,"result":{"currentProjectId":null,"openProjectCount":0,"activeRunId":null,"logEnabled":true}}
```

## 4. 工程

### 4.1 新建、打开、查询和切换

新建或打开成功即激活，不关闭旧工程。打开同一文件时切换到已加载实例，不从磁盘重新加载；打开失败保留原工程。`project.list` 仅列出已打开工程，按运行时 ID 升序，不扫描目录。`project.current` 在无工程时返回 `project:null`；未保存过的工程 `path:null`。

```jsonl
{"v":1,"id":"p1","cmd":"project.create","params":{"name":"瓶盖检测"}}
{"v":1,"id":"p1","ok":true,"result":{"projectId":"1"}}
{"v":1,"id":"p2","cmd":"project.open","params":{"path":"line1/cap.vipro"}}
{"v":1,"id":"p2","ok":true,"result":{"projectId":"2"}}
{"v":1,"id":"p3","cmd":"project.list","params":{}}
{"v":1,"id":"p3","ok":true,"result":{"currentProjectId":"2","projects":[{"projectId":"1","name":"瓶盖检测"},{"projectId":"2","name":"一号线"}]}}
{"v":1,"id":"p4","cmd":"project.current","params":{}}
{"v":1,"id":"p4","ok":true,"result":{"project":{"projectId":"1","name":"瓶盖检测","path":null,"dirty":true,"running":false,"taskCount":0}}}
{"v":1,"id":"p5","cmd":"project.switch","params":{"projectId":"2"}}
{"v":1,"id":"p5","ok":true,"result":{"projectId":"2"}}
```

`dirty` 表示是否存在未保存的持久化修改。执行期间不读取正在变化的变量，`project.current` 返回 `running:true, dirty:null`，结束后重新计算。

### 4.2 更名、保存和关闭

```jsonl
{"v":1,"id":"p6","cmd":"project.rename","params":{"projectId":"1","name":"瓶盖复检"}}
{"v":1,"id":"p6","ok":true,"result":{}}
{"v":1,"id":"p7","cmd":"project.saveAs","params":{"projectId":"1","path":"cap.vipro","overwrite":false}}
{"v":1,"id":"p7","ok":true,"result":{"path":"cap.vipro","dirty":false}}
{"v":1,"id":"p8","cmd":"project.save","params":{"projectId":"1"}}
{"v":1,"id":"p8","ok":true,"result":{"path":"cap.vipro","dirty":false}}
{"v":1,"id":"p9","cmd":"project.close","params":{"projectId":"1","discardUnsavedChanges":false}}
{"v":1,"id":"p9","ok":true,"result":{"currentProjectId":null}}
```

首次保存用 `saveAs`；无路径时 `save` 报 `PATH_REQUIRED`。`overwrite` 可省略，默认 `false`，目标存在报 `ALREADY_EXISTS`。即使为 `true` 也不覆盖其他已打开工程或不兼容文件。保存失败不切换路径、不清除修改标记。`discardUnsavedChanges` 可省略，默认 `false`，有修改时拒绝关闭；设为 `true` 明确放弃。关闭后激活剩余最大 ID 的工程，无剩余则为 `null`。关闭不删除文件。

### 4.3 工程基础信息

`name` 为保留键，只能经 `project.rename` 修改。元数据 `value` 二选一：`{"text":"UTF-8 文本"}` 或 `{"base64":"AQI="}`，后者为二进制。`set` 为新增或替换；读不存在的键报 `NOT_FOUND`，删除不存在的合法键按成功处理。

```jsonl
{"v":1,"id":"m1","cmd":"project.metadata.list","params":{"projectId":"1"}}
{"v":1,"id":"m1","ok":true,"result":{"keys":["author","preview"]}}
{"v":1,"id":"m2","cmd":"project.metadata.get","params":{"projectId":"1","key":"author"}}
{"v":1,"id":"m2","ok":true,"result":{"value":{"text":"张三"}}}
{"v":1,"id":"m3","cmd":"project.metadata.set","params":{"projectId":"1","key":"preview","value":{"base64":"AQI="}}}
{"v":1,"id":"m3","ok":true,"result":{}}
{"v":1,"id":"m4","cmd":"project.metadata.remove","params":{"projectId":"1","key":"preview"}}
{"v":1,"id":"m4","ok":true,"result":{}}
```

## 5. 任务

新任务追加到末尾，默认 `selected:true`。`task.list` 按执行顺序返回，`task.get` 返回单个同形对象。取消选中只影响工程级执行，不影响显式 `task.run`。删除任务同时释放其节点、绑定和私有变量，保留工程变量。

```jsonl
{"v":1,"id":"t1","cmd":"task.create","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"t1","ok":true,"result":{}}
{"v":1,"id":"t2","cmd":"task.list","params":{"projectId":"1"}}
{"v":1,"id":"t2","ok":true,"result":{"tasks":[{"taskId":"inspect","index":0,"selected":true,"nodeCount":1,"running":false}]}}
{"v":1,"id":"t3","cmd":"task.get","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"t3","ok":true,"result":{"taskId":"inspect","index":0,"selected":true,"nodeCount":1,"running":false}}
{"v":1,"id":"t4","cmd":"task.move","params":{"projectId":"1","taskId":"inspect","index":0}}
{"v":1,"id":"t4","ok":true,"result":{}}
{"v":1,"id":"t5","cmd":"task.setSelected","params":{"projectId":"1","taskId":"inspect","selected":false}}
{"v":1,"id":"t5","ok":true,"result":{}}
{"v":1,"id":"t6","cmd":"task.initialize","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"t6","ok":true,"result":{}}
{"v":1,"id":"t7","cmd":"task.release","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"t7","ok":true,"result":{}}
{"v":1,"id":"t8","cmd":"task.remove","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"t8","ok":true,"result":{}}
{"v":1,"id":"t9","cmd":"task.missingNodes","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"t9","ok":true,"result":{"missing":[{"nodeId":"check","typeKey":"image.threshold"}]}}
```

`task.initialize` 按顺序初始化已有实例，`task.release` 逆序释放资源但不删除定义，均跳过占位节点。节点异常报 `NODE_ERROR`，已完成的生命周期操作不回滚，可用 `node.list` 复查。`task.missingNodes` 依据节点记录按顺序生成，不解析告警文本。`running` 表示该任务已加入当前执行计划，不表示此刻正在执行其中某一节点。

## 6. 节点

### 6.1 类型、定义和生命周期

先用 `node.types` 获取已注册类型。示例中的 `image.threshold` 仅为类型键示例，仓库不保证提供该算法。新建未知类型报 `MISSING_FACTORY`；打开文件遇到缺失工厂则保留占位，可查询、改名、移动、删除、保存，但不可绑定、单独初始化、释放或执行。

```jsonl
{"v":1,"id":"n1","cmd":"node.types","params":{}}
{"v":1,"id":"n1","ok":true,"result":{"typeKeys":["image.threshold"],"inputCount":256,"outputCount":256}}
{"v":1,"id":"n2","cmd":"node.create","params":{"projectId":"1","taskId":"inspect","nodeId":"check","typeKey":"image.threshold","name":"阈值检测"}}
{"v":1,"id":"n2","ok":true,"result":{"state":"pending"}}
{"v":1,"id":"n3","cmd":"node.list","params":{"projectId":"1","taskId":"inspect"}}
{"v":1,"id":"n3","ok":true,"result":{"nodes":[{"nodeId":"check","index":0,"typeKey":"image.threshold","name":"阈值检测","state":"pending"}]}}
{"v":1,"id":"n4","cmd":"node.get","params":{"projectId":"1","taskId":"inspect","nodeId":"check"}}
{"v":1,"id":"n4","ok":true,"result":{"nodeId":"check","index":0,"typeKey":"image.threshold","name":"阈值检测","state":"initialized"}}
{"v":1,"id":"n5","cmd":"node.rename","params":{"projectId":"1","taskId":"inspect","nodeId":"check","name":"灰度检查"}}
{"v":1,"id":"n5","ok":true,"result":{}}
{"v":1,"id":"n6","cmd":"node.move","params":{"projectId":"1","taskId":"inspect","nodeId":"check","index":0}}
{"v":1,"id":"n6","ok":true,"result":{}}
{"v":1,"id":"n7","cmd":"node.initialize","params":{"projectId":"1","taskId":"inspect","nodeId":"check"}}
{"v":1,"id":"n7","ok":true,"result":{}}
{"v":1,"id":"n8","cmd":"node.release","params":{"projectId":"1","taskId":"inspect","nodeId":"check"}}
{"v":1,"id":"n8","ok":true,"result":{}}
{"v":1,"id":"n9","cmd":"node.remove","params":{"projectId":"1","taskId":"inspect","nodeId":"check"}}
{"v":1,"id":"n9","ok":true,"result":{}}
```

`node.create` 追加节点，`name` 可省略，默认 `""`。`state` 为 `initialized`（已初始化）、`pending`（初始化失败，允许补齐绑定后重试）、`released`（资源已释放）或 `missing`（仅占位）。创建实例失败报 `NODE_ERROR`；创建成功但首次初始化失败保留节点并返回 `pending`。显式初始化失败报 `NODE_ERROR`。移动时占位也计入下标。执行见第 8 节。

### 6.2 绑定与解绑

`direction` 为 `input` 或 `output`。`variable` 必须是第 7 节定义的作用域加 `variableId`。只允许当前工程或本任务的顶层变量，跨任务引用报 `INVALID_BINDING`，失败保留原绑定。`node.bind` 可覆盖原槽位，`node.unbind` 恢复默认 `Unknown`。`node.bindings` 仅列出已绑定槽位；删除变量自动解除所有相应绑定。绑定不入库，重开后需重新绑定。

```jsonl
{"v":1,"id":"b1","cmd":"node.bind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"input","slot":0,"variable":{"scope":"task","taskId":"inspect","variableId":"1"}}}
{"v":1,"id":"b1","ok":true,"result":{}}
{"v":1,"id":"b2","cmd":"node.bind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"output","slot":0,"variable":{"scope":"project","variableId":"1"}}}
{"v":1,"id":"b2","ok":true,"result":{}}
{"v":1,"id":"b3","cmd":"node.bindings","params":{"projectId":"1","taskId":"inspect","nodeId":"check"}}
{"v":1,"id":"b3","ok":true,"result":{"bindings":[{"direction":"input","slot":0,"variable":{"scope":"task","taskId":"inspect","variableId":"1"}},{"direction":"output","slot":0,"variable":{"scope":"project","variableId":"1"}}]}}
{"v":1,"id":"b4","cmd":"node.unbind","params":{"projectId":"1","taskId":"inspect","nodeId":"check","direction":"output","slot":0}}
{"v":1,"id":"b4","ok":true,"result":{}}
```

## 7. 工程变量和任务变量

### 7.1 指令

所有 `variable.*` 共用两种作用域：`"scope":"project"` 必须省略 `taskId`；`"scope":"task"` 必须带 `taskId`。作用域内名称唯一，列表按数字 ID 升序。`get` 用 `variableId` 或 `name` 二选一；修改和删除只用 ID。`create` 的 `temporary` 可省略，默认 `false`；`value` 必填并按 `type` 解码。已创建变量不改变类型或归属。

```jsonl
{"v":1,"id":"v1","cmd":"variable.create","params":{"projectId":"1","scope":"project","name":"matched","type":"Bool","temporary":false,"value":false}}
{"v":1,"id":"v1","ok":true,"result":{"variableId":"1"}}
{"v":1,"id":"v2","cmd":"variable.create","params":{"projectId":"1","scope":"task","taskId":"inspect","name":"threshold","type":"Int32","temporary":true,"value":128}}
{"v":1,"id":"v2","ok":true,"result":{"variableId":"1"}}
{"v":1,"id":"v3","cmd":"variable.list","params":{"projectId":"1","scope":"task","taskId":"inspect"}}
{"v":1,"id":"v3","ok":true,"result":{"variables":[{"variableId":"1","name":"threshold","type":"Int32","temporary":true}]}}
{"v":1,"id":"v4","cmd":"variable.get","params":{"projectId":"1","scope":"project","name":"matched"}}
{"v":1,"id":"v4","ok":true,"result":{"variableId":"1","name":"matched","type":"Bool","temporary":false,"value":true}}
{"v":1,"id":"v5","cmd":"variable.get","params":{"projectId":"1","scope":"task","taskId":"inspect","variableId":"1"}}
{"v":1,"id":"v5","ok":true,"result":{"variableId":"1","name":"threshold","type":"Int32","temporary":true,"value":140,"initialValue":128}}
{"v":1,"id":"v6","cmd":"variable.rename","params":{"projectId":"1","scope":"project","variableId":"1","name":"accepted"}}
{"v":1,"id":"v6","ok":true,"result":{}}
{"v":1,"id":"v7","cmd":"variable.setValue","params":{"projectId":"1","scope":"task","taskId":"inspect","variableId":"1","value":140}}
{"v":1,"id":"v7","ok":true,"result":{}}
{"v":1,"id":"v8","cmd":"variable.setInitialValue","params":{"projectId":"1","scope":"task","taskId":"inspect","variableId":"1","value":132}}
{"v":1,"id":"v8","ok":true,"result":{}}
{"v":1,"id":"v9","cmd":"variable.remove","params":{"projectId":"1","scope":"project","variableId":"1"}}
{"v":1,"id":"v9","ok":true,"result":{}}
```

`value` 为当前值，只有临时变量的 `get` 结果含 `initialValue`。`setValue` 只改当前值；`setInitialValue` 只改临时变量下次打开时的初值，对普通变量报 `INVALID_PARAMS`。普通变量保存当前值。赋值先完整校验，失败不破坏旧值和绑定。

### 7.2 所有可用类型的 `type` / `value` 定义

以下数组是字段示例集合，不是批量请求。按 [VITypeId](../../src/VIBase/VIType.h) 名称区分大小写；`Custom` 不支持。赋值沿用已有类型，无需重复传 `type`。

```json
[
  {"type":"Unknown","value":null},
  {"type":"Int8","value":-128},
  {"type":"UInt8","value":255},
  {"type":"Int16","value":-32768},
  {"type":"UInt16","value":65535},
  {"type":"Int32","value":-2147483648},
  {"type":"UInt32","value":4294967295},
  {"type":"Int64","value":"-9223372036854775808"},
  {"type":"UInt64","value":"18446744073709551615"},
  {"type":"Float","value":0.5},
  {"type":"Double","value":0.875},
  {"type":"Bool","value":true},
  {"type":"String","value":"检测完成"},
  {"type":"Char","value":65},
  {"type":"Array","value":[{"id":"0","name":"x","type":"Int32","value":10},{"id":"1","name":"y","type":"Double","value":12.5}]},
  {"type":"Struct","value":{"base64":"AQACAA=="}},
  {"type":"Enum","value":{"aliases":["通过","失败"],"values":["0","1"],"selected":0}}
]
```

- `Unknown` 只允许 `null`。8/16/32 位整数用 JSON 整数，按标称位宽及符号校验；`Char` 为 0–255 的单字节。64 位整数用规范十进制字符串，允许 `"0"`，有符号负数仅加 `-`，禁止 `+`、`-0` 和前导零。布尔值不用数字替代。
- `Float`、`Double` 常规值用有限 JSON 数，按目标精度转换并拒绝溢出。负零、无穷和 NaN 用 `{"bits":"80000000"}` 或 `{"bits":"7ff8000000000000"}`，分别为 8 或 16 位十六进制 IEEE 754 位型，高位在前，保留 NaN 载荷。
- `String` 为 UTF-8 字符串（可含 `\u0000`），非 UTF-8 字节用 `{"base64":"/w=="}`；`Struct` 总是原始字节对象。所有 Base64 使用标准字母表和规范填充，无空白，空字节为 `""`。
- `Array` 为有序元素数组，可异构、可空，最多嵌套 32 层。各元素保留 `id`（无符号 64 位十进制串，可为 `"0"`）、`name`（可为空串）、`type`、`value`，值递归遵循本节；不获得顶层作用域。`Enum` 使用等长非空别名数组和 Int64 字符串数组，`selected` 为 0 基有效下标，允许重复数值。数组元素名和枚举的每个别名均按 `String` 规则编码，保留非 UTF-8 字节。

## 8. 执行、状态和停止

### 8.1 启动

`mode` 必填，取 `once`（一次）或 `loop`（循环）。三个入口共用一套执行器和运行记录。`project.run` 按工程顺序执行选中任务，每个任务按节点顺序执行；`task.run` 只执行指定任务；`node.run` 只执行指定节点，不自动运行上游，也不修改任务选中状态。单节点沿用原有绑定、初始化、预处理、执行、停止和后处理流程。

```jsonl
{"v":1,"id":"r1","cmd":"project.run","params":{"projectId":"1","mode":"once"}}
{"v":1,"id":"r1","ok":true,"result":{"runId":"11"}}
{"v":1,"id":"r2","cmd":"task.run","params":{"projectId":"1","taskId":"inspect","mode":"loop"}}
{"v":1,"id":"r2","ok":true,"result":{"runId":"12"}}
{"v":1,"id":"r3","cmd":"node.run","params":{"projectId":"1","taskId":"inspect","nodeId":"check","mode":"once"}}
{"v":1,"id":"r3","ok":true,"result":{"runId":"13"}}
```

启动前检查当前工程、目标、执行器空闲、计划非空及目标范围内无占位节点。`node.run` 仅检查指定节点，同任务其他占位节点不阻止它执行；需新增单节点计划，不能直接复用当前整任务的 `prepare()`。首版协议对空计划统一报 `EMPTY_PLAN`（比现有单次空执行更严格）。准备成功、工作线程已接管后返回 `runId`，仅表示已受理，**不表示检测完成或产品合格**。

### 8.2 运行记录

```jsonl
{"v":1,"id":"r4","cmd":"run.status","params":{"runId":"12"}}
{"v":1,"id":"r4","ok":true,"result":{"runId":"12","projectId":"1","taskId":"inspect","nodeId":null,"mode":"loop","state":"running","error":null}}
{"v":1,"id":"r5","cmd":"run.stop","params":{"runId":"12"}}
{"v":1,"id":"r5","ok":true,"result":{"runId":"12","state":"stopping","error":null}}
{"v":1,"id":"r6","cmd":"run.wait","params":{"runId":"12","timeoutMs":3000}}
{"v":1,"id":"r6","ok":true,"result":{"runId":"12","state":"stopped","timedOut":false,"error":null}}
{"v":1,"id":"r7","cmd":"run.latest","params":{}}
{"v":1,"id":"r7","ok":true,"result":{"run":{"runId":"13","projectId":"1","taskId":"inspect","nodeId":"check","mode":"once","state":"failed","error":{"code":"RUN_FAILED","message":"节点初始化失败","details":{"taskId":"inspect","nodeId":"check"}}}}}
{"v":1,"id":"r8","cmd":"run.wait","params":{"runId":"11","timeoutMs":3000}}
{"v":1,"id":"r8","ok":true,"result":{"runId":"11","state":"succeeded","timedOut":false,"error":null}}
{"v":1,"id":"r9","cmd":"run.wait","params":{"runId":"12","timeoutMs":0}}
{"v":1,"id":"r9","ok":true,"result":{"runId":"12","state":"running","timedOut":true,"error":null}}
{"v":1,"id":"r10","cmd":"run.stop","params":{"runId":"13"}}
{"v":1,"id":"r10","ok":true,"result":{"runId":"13","state":"failed","error":{"code":"RUN_FAILED","message":"节点初始化失败","details":{"taskId":"inspect","nodeId":"check"}}}}
```

- `run.status` 返回目标而非执行游标：工程级 `taskId,nodeId` 都为 `null`，任务级仅 `nodeId:null`。`run.latest` 返回本进程最近受理的记录，无记录时 `run:null`。保留活动记录和最近 100 条终态记录，未知或已淘汰的 ID 报 `NOT_FOUND`。关闭工程后历史记录仍是值副本。
- `state` 为 `running`、`stopping` 或终态 `succeeded`、`stopped`、`failed`。所有含运行状态的对象都必须有 `error`，仅 `failed` 取第 2.2 节的错误对象，其余为 `null`。查询成功与执行失败可以同时成立。仅在 `succeeded` 后将 `variable.get` 读取的输出视作本轮完整结果。
- `run.stop` 只针对指定 ID，受理后返回 `stopping` 或已到达的终态。停止和自然完成在同一把状态锁下裁决：自然完成先提交则保持 `succeeded`；先受理停止则清理完成后记 `stopped`；收集到执行、停止或清理异常则优先记 `failed`。终态不可改写，重复停止幂等，不误停新运行。
- `run.wait` 的 `timeoutMs` 为 0–60000 的整数，0 表示立即查询；到期未完成返回当前状态和 `timedOut:true`，不会停止运行。终态可重复查询或等待，直到记录被淘汰。
- 活动期间仅允许 `system.*`、`run.*`、`log.*`、`project.list`、`project.current`、`task.list`、`task.get` 和 `node.types`。其余均报 `BUSY`。允许的只读命令使用安全快照；在任务切换间隙也不允许编辑、保存、关闭或重入执行。

### 8.3 线程约束

[VITaskRunner::start](../../src/VICore/VITask.cpp) 目前单次在调用线程同步执行，循环才启用后台线程，`stop()` 和 `wait()` 都可能阻塞。不能在唯一的收包线程里直接调用这些阻塞操作。

计划保留已有 C++ 调用语义，新增服务用的异步启动路径：控制线程串行验证及冻结执行计划，工作线程运行；停止请求由独立停止路径调用执行器，完成后统一收集异常并只发布一次终态。控制线程不持锁等待工作线程，`run.wait` 用完成通知和定时器延迟回复，同一连接仍可发送 `run.stop`。断开只取消该连接的等待及待发回复，已受理操作继续完成。限制待处理队列并在积压时暂停读入，单连接同时只允许一个未完成的 `run.wait`，额外等待报 `BUSY`。

## 9. 日志

修改对象是当前服务的 `vilog.conf` 和生效配置，不修改工程或已写出的日志。沿用 [VILogger.cpp](../../src/VILog/VILogger.cpp) 的六个配置键。`log.get` 返回完整生效值；`log.update` 的 `changes` 为下列六键的任意非空子集，省略的键保持原值；`log.reload` 立即重读固定配置文件。三者成功结果结构相同。

```jsonl
{"v":1,"id":"l1","cmd":"log.get","params":{}}
{"v":1,"id":"l1","ok":true,"result":{"level":"info","console":true,"file":"logs/visualinspection.log","directory_roll":"day","max_bytes":"5242880","max_files":3}}
{"v":1,"id":"l2","cmd":"log.update","params":{"changes":{"level":"debug","console":false,"file":"logs/inspect.log","directory_roll":"hour","max_bytes":"10M","max_files":5}}}
{"v":1,"id":"l2","ok":true,"result":{"level":"debug","console":false,"file":"logs/inspect.log","directory_roll":"hour","max_bytes":"10485760","max_files":5}}
{"v":1,"id":"l3","cmd":"log.reload","params":{}}
{"v":1,"id":"l3","ok":true,"result":{"level":"debug","console":false,"file":"logs/inspect.log","directory_roll":"hour","max_bytes":"10485760","max_files":5}}
{"v":1,"id":"l4","cmd":"log.write","params":{"level":"warn","message":"相机未就绪"}}
{"v":1,"id":"l4","ok":true,"result":{}}
```

- `level` 为 `trace/debug/info/warn/err/critical` 之一；`console` 为布尔值；`file` 受第 2.1 节限制，文件输出始终启用；`directory_roll` 为 `off/day/hour`。
- `max_bytes` 为正整数字符串，可带 `B`、`K/KB`、`M/MB`、`G/GB`，单位不区分大小写，按 1024 进位，换算后不得超过 `size_t` 上限，返回值统一为字节数字符串。`max_files` 为 1–200000 的整数，只计备份文件。
- `log.update` 与每秒一次的文件监视、主动重载共用一个串行配置入口。先合并并校验、准备输出端和同目录临时配置，再原子替换文件并以不抛异常的交换发布新配置，同步监视基线。成功才回复；失败保留旧生效配置并清理临时文件。外部编辑的错误文件不被自动覆盖。配置解析或启用失败报 `LOG_CONFIG_ERROR`，持久化失败报 `IO_ERROR`。
- `log.write` 使用服务端固定来源及客户端消息前缀，拒绝空消息和控制字符，不接受自定义源文件和行号。成功表示调用已完成，仍受级别过滤和异步刷新影响，不保证已落盘。

## 10. 联调顺序与实施计划

一条最小检测流程（引用上文请求 `id`，实际使用服务返回的 ID）：

1. `s1 → n1 → p1 → t1`：检查连接和工厂，创建工程、任务。若类型列表为空，需先由宿主提供实际工厂。
2. `v1 → v2 → n2 → b1 → b2 → t6`：创建输出和阈值变量，创建节点并绑定。示例假设测试节点接受 Int32 输入、Bool 输出。
3. `p7 → r1 → r8`：首次保存、执行并等待。将 `r8` 的 `runId` 换为 `r1` 所返回的值；超时则用新请求 ID 继续查询，失败读 `error`。
4. `v4 → p8 → p9`：执行状态为 `succeeded` 后读取结果，保存普通变量的新值，再关闭。用 `project.open` 打开刚保存的路径后重新绑定，临时变量从初值恢复。

实施分四步，文档确认后开始：

1. 在主程序接入 TCP、JSON 解析和构建开关，完成分帧、校验、连接限制、系统查询及退出处理。
2. 增加 VICore 命令入口、工厂注册与只读快照，接入工程、任务、节点、变量和绑定，复用现有存储。
3. 接入异步执行和停止、等待、断线恢复、运行互斥，验证单节点与工程执行共享同一生命周期。
4. 增加 VILog 配置入口与监视同步，完成 Windows 本机客户端联调、禁用模块构建及既有测试回归。

## 11. 验证点

以下为拟新增的可执行测试及断言，均**未验证**。测试使用独立临时目录、可控测试工厂和本机 TCP 客户端，不依赖真实相机或示例算法。

- V1 `VITcpServiceTests.Startup`：启动后连接 7777 并 ping，端口冲突失败，拒绝第二连接，退出时节点 DLL 的最后一条日志在卸载前写出，退出后端口可复用。另用独立构建脚本验证关闭 VICore 时不启动服务、关闭 VILog 时可启动服务，不依赖禁用 VICore 后被跳过的测试目录。
- V2 `VITcpProtocolTests.Frames`：逐字节拆中文、多帧合发、CRLF、坏 UTF-8、重复键、重复 ID、错误版本、未知指令、残帧断开；覆盖 65536/65537 个 ID、128/129 层容器、请求及响应恰好 1 MiB 和多 1 字节，写命令回包超限时无副作用。
- V3 `VITcpProtocolTests.CommandCatalog`：逐对解析本文请求和回复，命令集合与实际路由双向一致；逐项覆盖缺字段、额外字段、互斥字段、类型错误和成功/失败信封。
- V4 `VITcpProjectTests.Lifecycle`：新建、同文件复开、多工程切换、过期目标、元数据文本/二进制、未保存关闭、保存失败及路径越界，重开核对内容和顺序。
- V5 `VITcpTaskNodeTests.Edit`：任务选中、排序、删除、节点命名、移动、单个与批量初始化/释放、工厂缺失、占位保存、初始化失败后补绑定重试。
- V6 `VITcpVariableTests.RoundTrip`：第 7.2 节全部类型、64 位边界、特殊浮点、非法 Base64、非 UTF-8 元素名和别名、数组深度 32/33、枚举重复值、临时初值与当前值、跨作用域同名同 ID。
- V7 `VITcpTaskNodeTests.Bindings`：输入输出槽位 0/255/256、错误归属、解绑、删除变量自动解绑、重开后无绑定、原绑定在失败后不变。
- V8 `VITcpRunTests.Execution`：三个执行范围、两种模式、空计划、跳过未选中任务、混合任务整体拒绝而正常单节点可运行、执行顺序、运行时互斥、异常终态和输出变量读取。
- V9 `VITcpRunTests.StopAndReconnect`：同连接等待期间停止、超时不取消、停止与自然完成竞争、重复停止和等待、断线重连查状态、第 101 条终态淘汰最旧记录、旧 ID 不影响新运行、退出等待清理、每次执行只停止一次。
- V10 `VITcpLogTests.Settings`：逐项修改六键并重启核对，主动和自动重载、级别过滤、禁用日志、无效路径、写文件失败以及旧配置继续生效。
- V11 `VITcpServiceTests.Inspection`：用测试节点执行第 10 节完整流程，核对响应 ID、输出、修改标记和重新打开后的临时初值。
