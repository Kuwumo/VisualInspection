# SW-002 TCP 指令服务与 JSON 协议 v1

状态：已确认（2026-12-18，按用户指示实现本协议，并采用独立协议模块与日志注入）。工程文件沿用 [SW-001](SW-001-工程存储.md) 和 [VIPR v4](../VIProjectStorage.md)。

共 63 条指令，包括系统 4 条、工程及元数据 13 条、任务 9 条、节点配置及绑定 17 条、变量 9 条、执行控制 7 条、日志 4 条。首次联调按第 10 节的顺序发送。

## 1. 目标与边界

启动 `VisualInspection` 后，`main()` 初始化服务并监听 TCP `127.0.0.1:7777`。客户端通过一条长连接管理多个工程，编辑任务、节点、变量和绑定，启动检测，读取结果，修改日志配置。断开连接不关闭工程、不停止检测；重新连接后先查 `system.status`。

建议首版只接受本机可信客户端，同一时刻只有一个控制连接，多个工程共享一个执行器。其他连接收到 `SERVER_BUSY` 后关闭。回环地址不等于身份认证；不可信多用户环境或跨机器控制需先另行设计身份验证、权限和传输加密，不能直接放开监听地址。

### 1.1 与现有代码的关系

- [main.cpp](../../src/main.cpp) 负责创建日志、监听 `127.0.0.1:7777`、收发字节和退出清理。`main` 不解析 JSON，也不执行工程、任务或节点的运行时操作。读到数据后交给协议类，再把协议类返回的回复写回连接。写回后查询 `closeRequested()`，为真则关闭该连接。
- 协议层独立为 `src/VIProtocol/`，构建为动态库并导出解析类。解析类负责分帧、JSON 校验、指令路由和回复编码，自己不监听端口。JSON 只出现在该模块。
- [VICore.h](../../src/VICore/VICore.h) 扩展为持有运行时状态的公开类，覆盖工程、任务、节点、变量、绑定和执行。协议类只链接公开 `VICore`，不链接 `VICoreInternal`，不持有节点或变量的裸指针。公开方法返回值副本或结构化错误。
- 协议类只调用公开 `VICore`。`VICore` 内部再适配 [VIProjectManager](../../src/VICore/VIProjectManager.h)、[VIProjectRuntime](../../src/VICore/VIProjectRuntime.h)、[VITask / VITaskRunner](../../src/VICore/VITask.h) 和 [VIVariableManager](../../src/VICore/VIVariableManager.h)。这些内部类不导出。`VICore` 提供只读快照（节点状态、绑定、变量初始值和当前值）、按类型键创建节点、单节点初始化/释放/执行和异步运行记录。
- `system.*` 由协议类汇总；`log.*` 由协议类调用 [VILog](../../src/VILog/VILogger.h)。`main` 创建全进程唯一的日志实例，注入 VIBase、VICore 和协议类。Runtime 按 `info`、`debug`、`err` 等现有级别记录操作。日志支持写消息、监视配置文件，以及生效配置查询、更新和主动重载。日志不属于某个工程。
- 不传 DLL 路径、函数地址、内存地址或上下文；不开放任意文件读写、删除工程文件或修改历史日志。当前 [VINodeArgs](../../src/VIBase/VINodeArgs.h) 没有通用算法参数模型，首版不定义任意 `params` 写入节点的接口。任务有独立显示名，任务 ID、节点 ID 和类型键不支持原地修改。

### 1.2 启动和退出

1. 启用 VICore 时从可执行文件目录加载 software.viconf，仅在新文件不存在时尝试 toolbox.viconf。监听端口、工程目录及日志设置来自[软件配置](SW-003-软件配置.md)。本文使用默认配置。未构建 VILog 或 log_enabled 为 0 时，log.* 返回 NOT_SUPPORTED。
2. 向 VICore 注入日志后创建协议类。工具箱 v2 中指定 DLL 的类型由 [SW-005](SW-005-工具箱动态库插件管理.md) 加载器按需解析。其他类型沿用宿主注册工厂。默认工具箱未预装算法，允许空目录启动。
3. 初始化网络并独占绑定端口，开始接收请求。已启用的日志初始化失败、工厂注册失败或端口占用时，报告具体原因，逆序清理并以非零状态退出，不静默改端口。
4. 本机退出信号触发停止接入、拒绝新请求、取消等待、协作停止并回收执行器。退出时保留未保存的工程文件并给出本地告警，客户端应先保存。关闭连接后销毁工程和节点，再卸载节点 DLL，最后销毁日志实例并排空异步队列。日志器在入队时保存源文件名副本，确保插件卸载后仍可格式化日志。启动失败回滚也遵守此顺序。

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
- `taskId` 为小写 UUID v4，`nodeId` 和 `typeKey` 为非空 UTF-8 字符串，区分大小写。任务 ID 在工程内唯一，节点 ID 在任务内唯一。工程名、变量名和元数据键非空，节点显示名可以为空或重复。文本标识不得含 NUL。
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
{"v":1,"id":"s2","ok":true,"result":{"protocol":1,"coreVersion":"0.0.3.0","logVersion":"0.0.1.0"}}
{"v":1,"id":"s3","cmd":"system.status","params":{}}
{"v":1,"id":"s3","ok":true,"result":{"currentProjectId":null,"openProjectCount":0,"activeRunId":null,"logEnabled":true}}
```

## 4. 工程

### 4.1 新建、打开、查询和切换

projectUid 为持久 UUID，projectId 为当前会话句柄。工程允许同名。不同路径的已打开工程具有相同 UUID 时，uidConflict 为 true。另存到新路径后使用响应中的最新 UUID。作者和备注沿用 metadata 接口，仅接受文本。安全预留列非空时返回 UNSUPPORTED_PROJECT_SECURITY。

新建或打开成功即激活，不关闭旧工程。打开同一文件时切换到已加载实例，不从磁盘重新加载；打开失败保留原工程。`project.list` 仅列出已打开工程，按运行时 ID 升序，不扫描目录。`project.current` 在无工程时返回 `project:null`；未保存过的工程 `path:null`。

```jsonl
{"v":1,"id":"p1","cmd":"project.create","params":{"name":"瓶盖检测"}}
{"v":1,"id":"p1","ok":true,"result":{"projectId":"1","projectUid":"63d3f86b-00fd-4d00-b39f-07ca7c454bed","uidConflict":false}}
{"v":1,"id":"p2","cmd":"project.open","params":{"path":"line1/cap.vipro"}}
{"v":1,"id":"p2","ok":true,"result":{"projectId":"2","projectUid":"14397e57-bacb-4377-86e7-938b784ad2bd","uidConflict":false}}
{"v":1,"id":"p3","cmd":"project.list","params":{}}
{"v":1,"id":"p3","ok":true,"result":{"currentProjectId":"2","projects":[{"projectId":"1","name":"瓶盖检测","projectUid":"63d3f86b-00fd-4d00-b39f-07ca7c454bed","uidConflict":false,"path":null},{"projectId":"2","name":"一号线","projectUid":"14397e57-bacb-4377-86e7-938b784ad2bd","uidConflict":false,"path":"line1/cap.vipro"}]}}
{"v":1,"id":"p4","cmd":"project.current","params":{}}
{"v":1,"id":"p4","ok":true,"result":{"project":{"projectId":"2","name":"一号线","path":"line1/cap.vipro","dirty":false,"running":false,"taskCount":0,"projectUid":"14397e57-bacb-4377-86e7-938b784ad2bd","uidConflict":false,"author":null,"remarks":null,"createdAt":null,"updatedAt":"2026-12-21T08:30:00.000Z"}}}
{"v":1,"id":"p5","cmd":"project.switch","params":{"projectId":"1"}}
{"v":1,"id":"p5","ok":true,"result":{"projectId":"1"}}
```

`dirty` 表示是否存在未保存的持久化修改。执行期间不读取正在变化的变量，`project.current` 返回 `running:true, dirty:null`，结束后重新计算。

### 4.2 更名、保存和关闭

```jsonl
{"v":1,"id":"p6","cmd":"project.rename","params":{"projectId":"1","name":"瓶盖复检"}}
{"v":1,"id":"p6","ok":true,"result":{}}
{"v":1,"id":"p7","cmd":"project.saveAs","params":{"projectId":"1","path":"cap.vipro","overwrite":false}}
{"v":1,"id":"p7","ok":true,"result":{"path":"cap.vipro","dirty":false,"projectId":"1","projectUid":"63d3f86b-00fd-4d00-b39f-07ca7c454bed","uidConflict":false}}
{"v":1,"id":"p8","cmd":"project.save","params":{"projectId":"1"}}
{"v":1,"id":"p8","ok":true,"result":{"path":"cap.vipro","dirty":false,"projectId":"1","projectUid":"63d3f86b-00fd-4d00-b39f-07ca7c454bed","uidConflict":false}}
{"v":1,"id":"p9","cmd":"project.close","params":{"projectId":"1","discardUnsavedChanges":false}}
{"v":1,"id":"p9","ok":true,"result":{"currentProjectId":"2"}}
```

保存按钮按 `project.current` 返回的工程路径选择命令。无路径时选择文件并调用 `project.saveAs`，已有路径时调用 `project.save`。无路径直接调用 `project.save` 返回 `PATH_REQUIRED`。

| `project.saveAs` 的目标 | 处理方式 |
| --- | --- |
| 当前文件或指向它的等价路径 | 按普通保存处理，保留原路径、持久 ID 和创建时间。省略 `overwrite` 或传 `false` 均可重复保存 |
| 新路径 | 直接保存。已保存工程另存为新文件时生成新持久 ID |
| 其他工程正在使用的文件 | 返回 `FILE_IN_USE`，即使传 `overwrite:true` 也拒绝 |
| 其他已存在但未打开的文件 | 默认返回 `ALREADY_EXISTS`。界面应提示更换文件名或确认覆盖，仅在确认后传 `overwrite:true` 重试。仍拒绝不兼容文件 |

保存失败不切换路径、不清除修改标记。关闭时 `discardUnsavedChanges` 默认 `false`，有修改时拒绝关闭。设为 `true` 明确放弃。关闭后激活剩余最大 ID 的工程，无剩余则为 `null`。关闭不删除文件。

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

`task.create` 接收非空的 `name`，由服务端生成并返回 `taskId`。名称可以重复，不能用作查询、绑定或执行的依据。后续请求使用实际返回的 UUID。新任务追加到末尾，默认 `selected:true`。`task.list` 按执行顺序返回，`task.get` 返回单个同形对象。取消选中只影响工程级执行，不影响显式 `task.run`。删除任务同时释放其节点、绑定和私有变量，保留工程变量。

```jsonl
{"v":1,"id":"t1","cmd":"task.create","params":{"projectId":"1","name":"inspect"}}
{"v":1,"id":"t1","ok":true,"result":{"taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"t2","cmd":"task.list","params":{"projectId":"1"}}
{"v":1,"id":"t2","ok":true,"result":{"tasks":[{"taskId":"83b139ba-8636-4260-93d5-108dcf10a412","name":"inspect","index":0,"selected":true,"nodeCount":1,"running":false}]}}
{"v":1,"id":"t3","cmd":"task.get","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"t3","ok":true,"result":{"taskId":"83b139ba-8636-4260-93d5-108dcf10a412","name":"inspect","index":0,"selected":true,"nodeCount":1,"running":false}}
{"v":1,"id":"t4","cmd":"task.move","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","index":0}}
{"v":1,"id":"t4","ok":true,"result":{}}
{"v":1,"id":"t5","cmd":"task.setSelected","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","selected":false}}
{"v":1,"id":"t5","ok":true,"result":{}}
{"v":1,"id":"t6","cmd":"task.initialize","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"t6","ok":true,"result":{}}
{"v":1,"id":"t7","cmd":"task.release","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"t7","ok":true,"result":{}}
{"v":1,"id":"t8","cmd":"task.remove","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"t8","ok":true,"result":{}}
{"v":1,"id":"t9","cmd":"task.missingNodes","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"t9","ok":true,"result":{"missing":[{"nodeId":"check","typeKey":"image.threshold"}]}}
```

`task.initialize` 按顺序初始化已有实例，`task.release` 逆序释放资源但不删除定义，均跳过占位节点。节点异常报 `NODE_ERROR`，已完成的生命周期操作不回滚，可用 `node.list` 复查。`task.missingNodes` 依据节点记录按顺序生成，不解析告警文本。`running` 表示该任务已加入当前执行计划，不表示此刻正在执行其中某一节点。

## 6. 节点

### 6.1 类型、定义和生命周期

工具箱查询均使用空参数，执行期间也可调用。system.settings 返回启动设置，variable.types 返回当前工具箱允许的变量类型。下例仅展示部分类型。

```jsonl
{"v":1,"id":"v0","cmd":"variable.types","params":{}}
{"v":1,"id":"v0","ok":true,"result":{"types":[{"type":"Unknown","typeId":0,"category":"Basic"},{"type":"Int32","typeId":5,"category":"Basic"},{"type":"Struct","typeId":101,"category":"Complex"}]}}
{"v":1,"id":"s4","cmd":"system.settings","params":{}}
{"v":1,"id":"s4","ok":true,"result":{"runtimeVersion":"0.0.3.0","listenHost":"127.0.0.1","listenPort":7777,"projectDirectory":"projects","logEnabled":true,"logConfig":"vilog.conf"}}
```

先用 `node.types` 获取分组类型。查询列出启用的插件声明及已有工厂的启用类型，不触发 DLL 加载。示例中的 `image.threshold` 仅为类型键示例。未知、禁用或加载失败的类型在创建时返回 `MISSING_FACTORY`，可查看 `error.details.reason`。插件构造失败返回 `NODE_ERROR`。重开工程时缺失的节点保留占位，可查询、改名、移动、删除和保存，无法执行。

```jsonl
{"v":1,"id":"n1","cmd":"node.types","params":{}}
{"v":1,"id":"n1","ok":true,"result":{"groups":[{"groupId":"inspect","name":"检测","types":[{"typeKey":"image.threshold","name":"阈值检测","inputs":[{"slot":0,"name":"image","type":"Struct","required":true},{"slot":1,"name":"threshold","type":"Int32","required":true}],"outputs":[{"slot":0,"name":"matched","type":"Bool","required":true}]}]}]}}
{"v":1,"id":"n2","cmd":"node.create","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","typeKey":"image.threshold","name":"阈值检测"}}
{"v":1,"id":"n2","ok":true,"result":{"state":"pending"}}
{"v":1,"id":"n3","cmd":"node.list","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"n3","ok":true,"result":{"nodes":[{"nodeId":"check","index":0,"typeKey":"image.threshold","name":"阈值检测","state":"pending"}]}}
{"v":1,"id":"n4","cmd":"node.get","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}
{"v":1,"id":"n4","ok":true,"result":{"nodeId":"check","index":0,"typeKey":"image.threshold","name":"阈值检测","state":"initialized"}}
{"v":1,"id":"n5","cmd":"node.rename","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","name":"灰度检查"}}
{"v":1,"id":"n5","ok":true,"result":{}}
{"v":1,"id":"n6","cmd":"node.move","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","index":0}}
{"v":1,"id":"n6","ok":true,"result":{}}
{"v":1,"id":"n7","cmd":"node.initialize","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}
{"v":1,"id":"n7","ok":true,"result":{}}
{"v":1,"id":"n8","cmd":"node.release","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}
{"v":1,"id":"n8","ok":true,"result":{}}
{"v":1,"id":"n9","cmd":"node.remove","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}
{"v":1,"id":"n9","ok":true,"result":{}}
```

`node.create` 追加节点，`name` 可省略，默认 `""`。`state` 为 `initialized`（已初始化）、`pending`（初始化失败，允许补齐绑定后重试）、`released`（资源已释放）或 `missing`（仅占位）。创建实例失败报 `NODE_ERROR`；创建成功但首次初始化失败保留节点并返回 `pending`。显式初始化失败报 `NODE_ERROR`。移动时占位也计入下标。执行见第 8 节。

### 6.2 绑定与解绑

输入默认值通过 `node.default.get`、`node.default.set` 和 `node.default.clear` 读写。三者都需要 projectId、taskId、nodeId、slot，设置还需 type 和 value。get 返回 source、instanceDefault 和有效值，未设置时省略 type 和 value。运行时拒绝访问。详见 [SW-004](SW-004-系统工具-文本工具.md)。

新文本节点直接绑定数据槽位后即可执行。若 node.get 或 node.list 返回 legacyInputs=true，应按旧布局显示 250～255 号数据槽位，并提示 warning。

`direction` 为 `input` 或 `output`。`variable` 必须是第 7 节定义的作用域加 `variableId`。允许当前工程、本任务的顶层变量，输入还可引用同任务上游节点输出，跨任务引用报 `INVALID_BINDING`，失败保留原绑定。`node.bind` 可覆盖原槽位，`node.unbind` 恢复节点自身的变量或默认 `Unknown`。`node.bindings` 仅列出已绑定槽位。删除变量自动解除所有相应绑定。VIPR v5 保存并恢复绑定。多类型槽位返回 `acceptedTypes` 数组，单类型仍返回 `type`。

空闲时可调用 `node.config.set`，参数为 `projectId`、`taskId`、`nodeId` 和 JSON 对象 `config`，整体替换节点配置。失败保留上一次配置。`node.config.get` 使用前三个参数，返回 `result.config`。示例见 [SW-004](SW-004-系统工具-文本工具.md)。

```jsonl
{"v":1,"id":"b1","cmd":"node.bind","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","direction":"input","slot":0,"variable":{"scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","variableId":"1"}}}
{"v":1,"id":"b1","ok":true,"result":{}}
{"v":1,"id":"b2","cmd":"node.bind","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","direction":"output","slot":0,"variable":{"scope":"project","variableId":"1"}}}
{"v":1,"id":"b2","ok":true,"result":{}}
{"v":1,"id":"b3","cmd":"node.bindings","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}
{"v":1,"id":"b3","ok":true,"result":{"bindings":[{"direction":"input","slot":0,"variable":{"scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","variableId":"1"}},{"direction":"output","slot":0,"variable":{"scope":"project","variableId":"1"}}]}}
{"v":1,"id":"b4","cmd":"node.unbind","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","direction":"output","slot":0}}
{"v":1,"id":"b4","ok":true,"result":{}}
```

## 7. 工程变量和任务变量

### 7.1 指令

### 节点输出引用（VIPR v10）

`scope` 为 `node` 时同时提供 `taskId` 和来源 `nodeId`。`variable.list`、`variable.get` 仅返回公开输出。私有输入不在列表中，按 ID 读取返回 `NOT_FOUND`。写操作返回 `READ_ONLY`。界面可按节点执行顺序列出上游节点，按输入槽位类型过滤输出。绑定对象中的 `nodeId` 指来源，外层 `nodeId` 指使用者。

```jsonl
{"v":1,"id":"out1","cmd":"variable.list","params":{"projectId":"1","scope":"node","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"detect"}}
{"v":1,"id":"out2","cmd":"node.bind","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"text","direction":"input","slot":1,"variable":{"scope":"node","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"detect","variableId":"8"}}}
```

示例假设上游输出 ID 为 `8`。请使用实际查询结果。跨任务、自引用、引用私有输入、逆序引用和破坏依赖顺序的移动返回 `INVALID_BINDING`。删除仍被引用的节点返回 `NODE_IN_USE`。解除引用后可删除。

### 工程与任务变量

`"scope":"project"` 必须省略 `taskId`；`"scope":"task"` 必须带 `taskId`。作用域内名称唯一，列表按数字 ID 升序。`get` 用 `variableId` 或 `name` 二选一；修改和删除只用 ID。`create` 的 `temporary` 可省略，默认 `false`；`value` 和 `initialValue` 均可省略，默认使用类型默认值。请使用创建返回的变量 ID，节点自动变量不占用任务作用域 ID。已创建变量不改变类型或归属。

```jsonl
{"v":1,"id":"v1","cmd":"variable.create","params":{"projectId":"1","scope":"project","name":"matched","type":"Bool","temporary":false,"value":false}}
{"v":1,"id":"v1","ok":true,"result":{"variableId":"1"}}
{"v":1,"id":"v2","cmd":"variable.create","params":{"projectId":"1","scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","name":"threshold","type":"Int32","temporary":true,"value":128}}
{"v":1,"id":"v2","ok":true,"result":{"variableId":"1"}}
{"v":1,"id":"v3","cmd":"variable.list","params":{"projectId":"1","scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412"}}
{"v":1,"id":"v3","ok":true,"result":{"variables":[{"variableId":"1","name":"threshold","type":"Int32","temporary":true,"isAuto":false}]}}
{"v":1,"id":"v4","cmd":"variable.get","params":{"projectId":"1","scope":"project","name":"matched"}}
{"v":1,"id":"v4","ok":true,"result":{"variableId":"1","name":"matched","type":"Bool","temporary":false,"isAuto":false,"initialValue":false,"value":true}}
{"v":1,"id":"v5","cmd":"variable.get","params":{"projectId":"1","scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","variableId":"1"}}
{"v":1,"id":"v5","ok":true,"result":{"variableId":"1","name":"threshold","type":"Int32","temporary":true,"isAuto":false,"value":140,"initialValue":128}}
{"v":1,"id":"v6","cmd":"variable.rename","params":{"projectId":"1","scope":"project","variableId":"1","name":"accepted"}}
{"v":1,"id":"v6","ok":true,"result":{}}
{"v":1,"id":"v7","cmd":"variable.setValue","params":{"projectId":"1","scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","variableId":"1","value":140}}
{"v":1,"id":"v7","ok":true,"result":{}}
{"v":1,"id":"v8","cmd":"variable.setInitialValue","params":{"projectId":"1","scope":"task","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","variableId":"1","value":132}}
{"v":1,"id":"v8","ok":true,"result":{}}
{"v":1,"id":"v9","cmd":"variable.remove","params":{"projectId":"1","scope":"project","variableId":"1"}}
{"v":1,"id":"v9","ok":true,"result":{}}
```

**VIPR v10（TCP 协议版本仍为 1）。** 见 [SW-001](SW-001-工程存储.md)。

| 命令 | 目标行为 |
| --- | --- |
| `variable.create` | 兼容只传 `value` 的客户端。可选传 `initialValue`，只给一项时同时初始化两值，都传时分别赋值 |
| `variable.get` | 普通和临时变量均返回 `initialValue` 与 `value`。`get` 和 `list` 返回 `isAuto`，自动变量另提供 `nodeId`、`direction` 和 `slot` |
| `variable.setInitialValue` | 普通和临时变量均可修改初始值，现有请求参数 `value` 保持不变 |
| `variable.setValue` | 仅修改当前值 |
| `variable.reset` | 通过作用域、任务 ID（任务变量）和变量 ID 定位，将初始值复制到当前值 |

界面分别显示“初始值”和“当前值”。重开后读取已保存的当前值，禁止自动发送重置命令。两值按同一类型校验，非法赋值保持原值和绑定不变。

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
{"v":1,"id":"r2","cmd":"task.run","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","mode":"loop"}}
{"v":1,"id":"r2","ok":true,"result":{"runId":"12"}}
{"v":1,"id":"r3","cmd":"node.run","params":{"projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","mode":"once"}}
{"v":1,"id":"r3","ok":true,"result":{"runId":"13"}}
```

启动前检查当前工程、目标、执行器空闲、计划非空及目标范围内无占位节点。`node.run` 仅检查指定节点，同任务其他占位节点不阻止它执行；需新增单节点计划，不能直接复用当前整任务的 `prepare()`。首版协议对空计划统一报 `EMPTY_PLAN`（比现有单次空执行更严格）。准备成功、工作线程已接管后返回 `runId`，仅表示已受理，**不表示检测完成或产品合格**。

### 8.2 运行记录

```jsonl
{"v":1,"id":"r4","cmd":"run.status","params":{"runId":"12"}}
{"v":1,"id":"r4","ok":true,"result":{"runId":"12","projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":null,"mode":"loop","state":"running","error":null}}
{"v":1,"id":"r5","cmd":"run.stop","params":{"runId":"12"}}
{"v":1,"id":"r5","ok":true,"result":{"runId":"12","state":"stopping","error":null}}
{"v":1,"id":"r6","cmd":"run.wait","params":{"runId":"12","timeoutMs":3000}}
{"v":1,"id":"r6","ok":true,"result":{"runId":"12","state":"stopped","timedOut":false,"error":null}}
{"v":1,"id":"r7","cmd":"run.latest","params":{}}
{"v":1,"id":"r7","ok":true,"result":{"run":{"runId":"13","projectId":"1","taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check","mode":"once","state":"failed","error":{"code":"RUN_FAILED","message":"节点初始化失败","details":{"taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}}}}
{"v":1,"id":"r8","cmd":"run.wait","params":{"runId":"11","timeoutMs":3000}}
{"v":1,"id":"r8","ok":true,"result":{"runId":"11","state":"succeeded","timedOut":false,"error":null}}
{"v":1,"id":"r9","cmd":"run.wait","params":{"runId":"12","timeoutMs":0}}
{"v":1,"id":"r9","ok":true,"result":{"runId":"12","state":"running","timedOut":true,"error":null}}
{"v":1,"id":"r10","cmd":"run.stop","params":{"runId":"13"}}
{"v":1,"id":"r10","ok":true,"result":{"runId":"13","state":"failed","error":{"code":"RUN_FAILED","message":"节点初始化失败","details":{"taskId":"83b139ba-8636-4260-93d5-108dcf10a412","nodeId":"check"}}}}
```

- `run.status` 返回目标而非执行游标：工程级 `taskId,nodeId` 都为 `null`，任务级仅 `nodeId:null`。`run.latest` 返回本进程最近受理的记录，无记录时 `run:null`。保留活动记录和最近 100 条终态记录，未知或已淘汰的 ID 报 `NOT_FOUND`。关闭工程后历史记录仍是值副本。
- `state` 为 `running`、`stopping` 或终态 `succeeded`、`stopped`、`failed`。所有含运行状态的对象都必须有 `error`，仅 `failed` 取第 2.2 节的错误对象，其余为 `null`。查询成功与执行失败可以同时成立。仅在 `succeeded` 后将 `variable.get` 读取的输出视作本轮完整结果。
- `run.stop` 只针对指定 ID，受理后返回 `stopping` 或已到达的终态。停止和自然完成在同一把状态锁下裁决：自然完成先提交则保持 `succeeded`；先受理停止则清理完成后记 `stopped`；收集到执行、停止或清理异常则优先记 `failed`。终态不可改写，重复停止幂等，不误停新运行。
- `run.wait` 的 `timeoutMs` 为 0–60000 的整数，0 表示立即查询；到期未完成返回当前状态和 `timedOut:true`，不会停止运行。终态可重复查询或等待，直到记录被淘汰。
- 活动期间仅允许 `system.*`、`run.*`、`log.*`、`project.list`、`project.current`、`task.list`、`task.get`、`node.types` 和 `variable.types`。其余均报 `BUSY`。允许的只读命令使用安全快照；在任务切换间隙也不允许编辑、保存、关闭或重入执行。

### 8.3 线程约束

[VITaskRunner::start](../../src/VICore/VITask.cpp) 目前单次在调用线程同步执行，循环才启用后台线程，`stop()` 和 `wait()` 都可能阻塞。不能在唯一的收包线程里直接调用这些阻塞操作。

保留已有 C++ 调用语义，服务使用异步启动路径：`VICore` 冻结执行计划后由工作线程运行；停止请求交给执行器，完成后统一收集异常并只发布一次终态。协议类的 `feed` 处理当次收到的字节并返回已经可以发送的回复。`run.wait` 若尚未结束，`feed` 不立即回复；`main` 随后调用 `poll` 取回延迟回复并写回同一连接，等待期间仍可继续 `feed` 后续的 `run.stop`。`FRAME_TOO_LARGE` 和 `RECONNECT_REQUIRED` 的回复由协议类生成，同时把 `closeRequested()` 置为真；`main` 写完该回复后关闭连接，不解析 JSON。断开时 `main` 调用 `disconnect`，只取消该连接的等待及待发回复，已受理操作继续完成。单连接同时只允许一个未完成的 `run.wait`，额外等待报 `BUSY`。第二个连接由 `main` 接受后，向协议类索取 `busyReply()` 并写回后关闭；该 JSON 仍由协议类生成，`main` 不拼接协议内容。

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

1. `s1 → n1 → p1 → t1`：检查连接和目录，创建工程、任务。若类型列表为空，先部署插件并更新工具箱，或为旧式条目注册工厂。
2. `v1 → v2 → n2 → b1 → b2 → t6`：创建输出和阈值变量，创建节点并绑定。示例假设测试节点接受 Int32 输入、Bool 输出。
3. `p7 → r1 → r8`：首次保存、执行并等待。将 `r8` 的 `runId` 换为 `r1` 所返回的值；超时则用新请求 ID 继续查询，失败读 `error`。
4. `v4 → p8 → p9`：执行状态为 `succeeded` 后读取结果，保存普通变量的新值，再关闭。用 `project.open` 打开刚保存的路径后重新绑定，普通和临时变量均恢复已保存的当前值。

实施分四步：

1. 扩展 VICore 公开接口、工厂注册、只读快照和异步执行，并把日志指针注入 VIBase 与 VICore。
2. 新建 `src/VIProtocol` 并导出解析类。`main` 监听端口，收包后交给协议类，再把回复写回。
3. 增加 VILog 配置入口与监视同步，按级别记录 Runtime、协议和主程序日志。
4. 完成 Windows 本机客户端联调、禁用模块构建及既有测试回归。

## 11. 验证点

2026-12-18，VS2022 x64，`build-tcp`。Debug 与 Release 的 CTest 均为 8/8 通过。`VITcpServiceTests` 启动 `VisualInspection.exe`，连接 `127.0.0.1:7777` 完成 ping、第二连接拒绝、端口冲突和端口复用。下列各点写明本次实际执行的检查；未执行的边界标为未验证。

- V1 `VITcpServiceTests`：启动后连接 7777 并 ping，端口冲突时第二个进程非零退出，第二连接返回 `SERVER_BUSY`，进程结束后端口可再监听。节点 DLL 卸载前的最后一条日志、关闭 VICore 不启动服务、关闭 VILog 仍可启动：未验证。
- V2 `VITcpProtocolTests`：逐字节拆帧、两帧合发、CRLF、坏 UTF-8、重复键、重复 ID、错误版本、未知指令、断开后丢弃残帧、128 层容器可解析、129 层容器拒绝、请求恰好 1 MiB 与多 1 字节、65536 个编号后再请求返回 `RECONNECT_REQUIRED`。响应恰好 1 MiB、写命令回包超限无副作用：未验证。
- V3 `VITcpProtocolTests`：57 条指令均能路由且不返回 `UNKNOWN_COMMAND`；覆盖缺 `params`、额外顶层字段、顶层数组和 ping 成功信封。逐对核对本节全部示例、互斥字段和全部类型错误：未验证。
- V4 `VITcpServiceTests`：新建两个工程、切换、列表、元数据文本和二进制、路径越界、另存、同文件复开、放弃未保存修改后关闭。过期目标、保存失败、重开核对内容和顺序：未验证。
- V5 `VITcpServiceTests`：创建两个任务、移动、取消选中、列出已注册 `probe`、创建并改名节点、未知类型返回 `MISSING_FACTORY`。节点移动、单个与批量初始化/释放、占位保存、初始化失败后补绑定重试：未验证。
- V6 `VITcpServiceTests`：第 7.2 节全部类型可创建，读取成功且结果含对应类型名，拒绝非规范 Int64 和非法 Base64，临时变量返回 `initialValue`。读回值与写入值逐项相等、特殊浮点、非 UTF-8 元素名和别名、数组深度 32/33、枚举重复值、跨作用域同名同 ID：未验证。
- V7 `VITcpServiceTests`：绑定输入槽 0、绑定输出、槽位 256 返回 `INVALID_PARAMS`、解绑输出。槽位 255、错误归属、删除变量自动解绑、重开后无绑定、失败后原绑定不变：未验证。
- V8 `VITcpServiceTests`：空任务 `once` 返回 `EMPTY_PLAN`，单节点 `once` 可启动并等到终态，循环执行期间 `project.rename` 返回 `BUSY`。工程级与任务级执行、`loop` 正常完成、跳过未选中任务、混合缺失节点、执行顺序、输出变量读取：未验证。
- V9 `VITcpServiceTests`：循环执行中 `timeoutMs:0` 返回超时，随后停止并等待终态，`disconnect` 后仍可查 `system.status`。同连接等待期间停止、停止与自然完成竞争、第 101 条终态淘汰、旧 ID 不影响新运行：未验证。
- V10 `VITcpServiceTests`：`log.get`、更新后回复含 `"level":"debug"` 和 `"console":false`、`log.reload`、`log.write`、拒绝 `../` 日志路径。六键逐项修改并重启核对、自动重载、级别过滤、写文件失败后旧配置继续生效、禁用 VILog 构建：未验证。
- V11 `VITcpServiceTests`：重新绑定输出，写入阈值，单节点执行并等待终态，然后保存工程。读取输出变量、核对修改标记、关闭后重开并检查临时初值：未验证。
