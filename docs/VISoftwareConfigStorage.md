# .viconf 软件配置存储表设计

**SQLite · 当前格式 VICF v2，兼容 v1 · [SW-003 软件配置](features/SW-003-软件配置.md)**

每套 Runtime 使用一个只读 SQLite 配置文件，默认名为 `software.viconf`。软件配置包含系统设置、变量类型目录和工具箱。只有下表前两张表属于工具箱。

| 表 | 每行表示 | 唯一标识 | 顺序 |
| --- | --- | --- | --- |
| `node_groups` | 工具箱中的一个一层分组 | `id` | 按 `position` 升序 |
| `nodes` | 一种可声明的节点类型 | `type_key` | 在所属分组内按 `position` 升序 |
| `variable_types` | 一种软件支持的变量类型，供工程变量、任务变量和工具槽位共用 | `type_id` | 按 `type_id` 升序 |
| `settings` | 一项系统设置 | `key` | 无 |

系统设置与变量类型独立于工具箱。工具箱可以没有分组或节点，变量类型表和系统设置表不得为空。节点引用一层分组，输入、输出定义写在节点行内。工程实例值和绑定见[工程存储设计](VIProjectStorage.md)。本次调整不增加表，也不改变现有数据库标识和列名。

## 1. 设计选择

| 问题 | 设计决定 | 对使用的影响 |
| --- | --- | --- |
| 工具箱如何定位工厂？ | v2 通过 `library` 指定插件，NULL 使用宿主注册工厂。 | 数据库不保存函数地址。详见 [SW-005](features/SW-005-工具箱动态库插件管理.md)。 |
| 输入输出如何存放？ | 每个节点一行，`inputs`、`outputs` 各保存一份 JSON 文本。 | 查询和绑定都按这份定义解释有效槽位。未列出的槽位视为未使用。 |
| 支持哪些变量类型？ | 由 `variable_types` 列出。`type_id` 和 `name` 必须与 [VITypeId](../src/VIBase/VIType.h) 一致。 | 创建变量和声明槽位类型时，只能使用本表中的类型。首版不含 `Custom`。 |
| Runtime 版本放在哪里？ | 作为系统设置表的必填键 `runtime_version`。 | 必须与当前 `VICore::version()` 完全一致，否则拒绝加载。 |
| 系统设置管哪些行为？ | 首版管理监听地址、监听端口、工程目录、日志开关和日志配置路径。 | `main` 启动时读取这些键。日志级别、滚动等细节仍由 `vilog.conf` 管理。 |
| 节点如何分组展示？ | 新增 `node_groups` 表。每个节点必须引用一个分组。分组和组内节点各自排序。 | 查询接口按分组返回可用工具。没有可用节点的分组不出现在可用列表中。 |

## 2. 一级字段与存储规则

- **只拆到一级。** 以每张表的一条记录为单位，一个可保存的一级字段对应一列。系统设置沿用键值对，每项占一行。不得把整个工具箱打包成一个二进制对象。
- **复合字段不展开。** 节点的输入、输出是有子字段的列表，在所属列中整体保存为 JSON 文本。不为每个槽位增加列、行或子表。
- **独立记录不重复保存。** 分组、节点类型、变量类型和设置键各有自己的标识。节点通过 `group_id` 引用分组，不把分组名称重复写入节点行。槽位通过类型名引用 `variable_types.name`，不再把类型编号重复写成另一套枚举。

下表只列持久化字段。除明确标为可空的字段外，其余字段均为 `NOT NULL`。文本按 UTF-8 保存，键、类型键和类型名区分大小写。“非空串”表示不允许 `''`。读取时校验 SQLite 实际存储类型。文本不得含 NUL。

### 2.1 分组表 `node_groups`

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `id` | TEXT | 分组标识，供节点引用 | 主键，非空串 | `'inspect'` |
| `name` | TEXT | 工具箱中的分组显示名 | 非空串，文件内唯一 | `'检测'` |
| `position` | INTEGER | 工具箱中的分组排列序号，从 1 开始 | 正整数，文件内唯一 | `2` |

分组只有一层。加载时保留空分组，查询时省略没有可见节点的分组。

### 2.2 节点表 `nodes`

每种工具保存一行。`type_key` 对应创建节点时使用的稳定类型键，与工程文件 `task_nodes.type_key` 使用同一套标识。

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `type_key` | TEXT | 节点类型键 | 主键，非空串 | `'image.threshold'` |
| `group_id` | TEXT | 所属分组的 `node_groups.id` | 外键，非空串 | `'inspect'` |
| `name` | TEXT | 工具箱中的显示名 | 非空串，允许重名 | `'阈值检测'` |
| `position` | INTEGER | 所属分组内的排列序号，从 1 开始 | 正整数，同一分组内唯一 | `1` |
| `inputs` | TEXT | 有效输入槽位定义 | JSON 数组，规则见第 2.5 节 | `'[{"slot":0,"name":"image","type":"Struct","required":true}]'` |
| `outputs` | TEXT | 有效输出槽位定义 | JSON 数组，规则见第 2.5 节 | `'[{"slot":0,"name":"matched","type":"Bool","required":true}]'` |
| `library` | TEXT | v2 插件相对路径 | NULL 表示宿主工厂，插件路径以程序旁的 Tools 为根，用正斜杠分隔 | `System/VIText.dll` |
| `enabled` | INTEGER | v2 启用标记 | 0 或 1，默认 1 | 1 |
| `version` | TEXT | v2 工具发布版本 | 可空，接口版本由 getApiVersion 校验 | `1.0.0` |

同一种类型在一个工具箱中只出现一次，也只属于一个分组。显示名可以与工程中的节点实例名不同；创建实例时仍由调用方传入实例显示名。`inputs` 和 `outputs` 允许为 `[]`，表示该方向没有可绑定槽位。节点实现仍保留 [VINode](../src/VIBase/VINode.h) 的 256 个输入槽位和 256 个输出槽位；工具箱只声明其中有效的槽位。

### 2.3 变量类型表 `variable_types`

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `type_id` | INTEGER | [VITypeId](../src/VIBase/VIType.h) 编号 | 主键，必须是下表列出的编号 | `5` |
| `name` | TEXT | 类型名 | 唯一，必须与同一行的 `type_id` 匹配 | `'Int32'` |
| `category` | INTEGER | 类型类别 | `1` 为基础类型，`2` 为复杂类型，必须与 `type_id` 匹配 | `1` |

首版允许的类型如下。`Custom`（103）不得出现。默认安装的工具箱写入下表全部 17 行。加载时允许只保留其中一部分，但节点槽位引用的类型必须出现在本表中。

| `type_id` | `name` | `category` |
| --- | --- | --- |
| 0 | `Unknown` | 1 |
| 1 | `Int8` | 1 |
| 2 | `UInt8` | 1 |
| 3 | `Int16` | 1 |
| 4 | `UInt16` | 1 |
| 5 | `Int32` | 1 |
| 6 | `UInt32` | 1 |
| 7 | `Int64` | 1 |
| 8 | `UInt64` | 1 |
| 9 | `Float` | 1 |
| 10 | `Double` | 1 |
| 11 | `Bool` | 1 |
| 12 | `String` | 1 |
| 13 | `Char` | 1 |
| 100 | `Array` | 2 |
| 101 | `Struct` | 2 |
| 102 | `Enum` | 2 |

`Unknown` 可以出现在类型表中，供创建变量使用。节点槽位的 `type` 不得为 `Unknown`。

### 2.4 系统设置表 `settings`

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `key` | TEXT | 设置键名 | 主键，非空串 | `'listen_port'` |
| `value` | TEXT | 该键对应的设置值 | 非空文本 | `'7777'` |

首版必填键如下。缺少任一必填键，或值不符合约束，拒绝加载。

| 键 | 约束 | 默认安装值 |
| --- | --- | --- |
| `runtime_version` | 与当前 `VICore::version()` 完全一致的版本字符串 | 实现时写入当时的版本；当前源码为 `0.0.3.0` |
| `listen_host` | 仅允许 `127.0.0.1` | `127.0.0.1` |
| `listen_port` | 十进制整数，范围 1 至 65535，无前导零 | `7777` |
| `project_directory` | 相对工作目录的路径，使用 `/`，不得为绝对路径、盘符或包含 `..`、控制字符 | `projects` |
| `log_enabled` | 仅允许 `0` 或 `1` | `1` |
| `log_config` | 相对工作目录的 `.conf` 路径，规则同 `project_directory` | `vilog.conf` |

未识别的键保留原值，首版不解释。`listen_host` 首版固定为本机回环地址，避免把服务直接暴露到非本机地址。`log_enabled` 为 `0` 时，即使构建了 VILog 也不创建日志实例。`log_config` 指向的文件仍使用现有 VILog 配置格式。

### 2.5 输入输出 JSON

`inputs` 和 `outputs` 必须是 UTF-8 JSON 数组，无 BOM。数组元素为对象，字段固定为：

| 字段 | 类型 | 约束 |
| --- | --- | --- |
| `slot` | JSON 整数 | 0 至 255，同一方向内唯一 |
| `name` | JSON 字符串 | 非空，不含 NUL |
| `type` | JSON 字符串 | 必须是本工具箱 `variable_types.name` 中的值，且不得为 `Unknown` |
| `required` | JSON 布尔值 | `true` 或 `false` |
| `role` | 可选字符串，仅输入 | `data` 为数据，`option` 为写入参数 |
| `defaultValue` | 可选标量，仅单类型输入 | 值须符合声明类型，64 位整数用十进制字符串。多类型槽位可单独设置带类型的实例默认值 |

SW-004 增加多类型槽位。用 `"acceptedTypes":["Int32","Double","String"]` 代替单个 `type` 字段，二者只能出现一个。类型列表非空且无重复，所有成员须在变量表中声明，不能包含 Unknown。绑定和工程恢复采用同一校验规则。

不接受额外字段、重复键、非数组顶层、注释或尾随内容。读取后按 `slot` 升序提供给查询接口；库中的数组顺序可以不连续，但同一方向不得重复槽位。`required` 首版只保存并返回，绑定和执行都不据此拦截。

## 3. 新文件建表 SQL

以下脚本用于初始化空库。构建时由 CMake 将 VICore 版本写入 SQL 模板，生成器在打包阶段执行该脚本。每次打开连接后执行 `PRAGMA foreign_keys = ON`。工具箱以只读方式打开，不在运行时执行本脚本。

```sql
PRAGMA foreign_keys = ON;
BEGIN IMMEDIATE;

CREATE TABLE node_groups (
    id       TEXT NOT NULL PRIMARY KEY
             CHECK (typeof(id) = 'text' AND id <> '' AND instr(id, char(0)) = 0),
    name     TEXT NOT NULL UNIQUE
             CHECK (typeof(name) = 'text' AND name <> '' AND instr(name, char(0)) = 0),
    position INTEGER NOT NULL UNIQUE
             CHECK (typeof(position) = 'integer' AND position > 0)
);

CREATE TABLE nodes (
    type_key TEXT NOT NULL PRIMARY KEY
             CHECK (typeof(type_key) = 'text' AND type_key <> '' AND instr(type_key, char(0)) = 0),
    group_id TEXT NOT NULL
             CHECK (typeof(group_id) = 'text' AND group_id <> '' AND instr(group_id, char(0)) = 0),
    name     TEXT NOT NULL
             CHECK (typeof(name) = 'text' AND name <> '' AND instr(name, char(0)) = 0),
    position INTEGER NOT NULL
             CHECK (typeof(position) = 'integer' AND position > 0),
    inputs   TEXT NOT NULL
             CHECK (typeof(inputs) = 'text' AND inputs <> '' AND instr(inputs, char(0)) = 0),
    outputs  TEXT NOT NULL
             CHECK (typeof(outputs) = 'text' AND outputs <> '' AND instr(outputs, char(0)) = 0),
    library  TEXT CHECK (library IS NULL OR (typeof(library)='text' AND library<>'')),
    enabled  INTEGER NOT NULL DEFAULT 1 CHECK (enabled IN (0,1)),
    version  TEXT CHECK (version IS NULL OR (typeof(version)='text' AND version<>'')),
    UNIQUE (group_id, position),
    FOREIGN KEY (group_id) REFERENCES node_groups(id)
);

CREATE TABLE variable_types (
    type_id  INTEGER NOT NULL PRIMARY KEY
             CHECK (typeof(type_id) = 'integer'),
    name     TEXT NOT NULL UNIQUE
             CHECK (typeof(name) = 'text' AND name <> '' AND instr(name, char(0)) = 0),
    category INTEGER NOT NULL
             CHECK (typeof(category) = 'integer' AND category IN (1, 2)),
    CHECK (
           (category = 1 AND type_id BETWEEN 0 AND 13)
        OR (category = 2 AND type_id IN (100, 101, 102))
    ),
    CHECK (
           (type_id = 0 AND name = 'Unknown')
        OR (type_id = 1 AND name = 'Int8')
        OR (type_id = 2 AND name = 'UInt8')
        OR (type_id = 3 AND name = 'Int16')
        OR (type_id = 4 AND name = 'UInt16')
        OR (type_id = 5 AND name = 'Int32')
        OR (type_id = 6 AND name = 'UInt32')
        OR (type_id = 7 AND name = 'Int64')
        OR (type_id = 8 AND name = 'UInt64')
        OR (type_id = 9 AND name = 'Float')
        OR (type_id = 10 AND name = 'Double')
        OR (type_id = 11 AND name = 'Bool')
        OR (type_id = 12 AND name = 'String')
        OR (type_id = 13 AND name = 'Char')
        OR (type_id = 100 AND name = 'Array')
        OR (type_id = 101 AND name = 'Struct')
        OR (type_id = 102 AND name = 'Enum')
    )
);

CREATE TABLE settings (
    key   TEXT NOT NULL PRIMARY KEY
          CHECK (typeof(key) = 'text' AND key <> '' AND instr(key, char(0)) = 0),
    value TEXT NOT NULL
          CHECK (typeof(value) = 'text' AND value <> '' AND instr(value, char(0)) = 0)
);

INSERT INTO variable_types (type_id, name, category) VALUES
    (0, 'Unknown', 1),
    (1, 'Int8', 1),
    (2, 'UInt8', 1),
    (3, 'Int16', 1),
    (4, 'UInt16', 1),
    (5, 'Int32', 1),
    (6, 'UInt32', 1),
    (7, 'Int64', 1),
    (8, 'UInt64', 1),
    (9, 'Float', 1),
    (10, 'Double', 1),
    (11, 'Bool', 1),
    (12, 'String', 1),
    (13, 'Char', 1),
    (100, 'Array', 2),
    (101, 'Struct', 2),
    (102, 'Enum', 2);

INSERT INTO settings (key, value) VALUES
    ('runtime_version', '0.0.3.0'),
    ('listen_host', '127.0.0.1'),
    ('listen_port', '7777'),
    ('project_directory', 'projects'),
    ('log_enabled', '1'),
    ('log_config', 'vilog.conf');

PRAGMA application_id = 0x56494346;
PRAGMA user_version = 2;
COMMIT;
```

SQL 检查非空、存储类型、类型编号与名称匹配、分组外键和组内节点序号唯一。应用还需检查 JSON 结构、槽位范围、类型引用、必填设置键和 Runtime 版本。`0x56494346` 对应 ASCII `VICF`。

默认安装库包含 System 分组和 System.Text 工具。实际生成脚本见 [software.sql.in](../src/VICore/software.sql.in)。下文为独立的建库示例。

## 4. 示例与读取结果

在上面的默认库中增加两个分组和两种工具。`image.threshold` 仅作为类型键示例，仓库不保证提供该算法。

```sql
BEGIN IMMEDIATE;
INSERT INTO node_groups (id, name, position) VALUES
    ('capture', '采集', 1),
    ('inspect', '检测', 2);

INSERT INTO nodes (type_key, group_id, name, position, inputs, outputs) VALUES
    ('camera.capture', 'capture', '采集图像', 1,
     '[]',
     '[{"slot":0,"name":"image","type":"Struct","required":true}]'),
    ('image.threshold', 'inspect', '阈值检测', 1,
     '[{"slot":0,"name":"image","type":"Struct","required":true},{"slot":1,"name":"threshold","type":"Int32","required":true}]',
     '[{"slot":0,"name":"matched","type":"Bool","required":true}]');
COMMIT;

SELECT id, name, position
FROM node_groups
ORDER BY position;

SELECT g.name AS group_name, n.type_key, n.name, n.position, n.inputs, n.outputs
FROM node_groups AS g
JOIN nodes AS n ON n.group_id = g.id
ORDER BY g.position, n.position;

SELECT type_id, name, category
FROM variable_types
ORDER BY type_id;

SELECT key, value
FROM settings
ORDER BY key;
```

加载成功后：

- 分组依次为 `采集`、`检测`。
- `采集` 中的工具为 `camera.capture`，`检测` 中的工具为 `image.threshold`。
- `camera.capture` 没有输入槽位，输出槽位 0 的类型为 `Struct`。
- `image.threshold` 的输入槽位 0、1 分别为 `Struct` 和 `Int32`，输出槽位 0 为 `Bool`。绑定输入槽位 2 会被拒绝。
- 变量类型表仍为 17 种。创建 `Custom` 变量会被拒绝。
- 系统设置给出监听 `127.0.0.1:7777`、工程目录 `projects`、启用日志并读取工作目录下的 `vilog.conf`。

对外返回已启用的插件以及有宿主工厂的已启用类型。查询不检查 DLL 是否可加载。指定 DLL 的类型与同名宿主工厂冲突时拒绝后到的声明。

## 5. 工具箱读取

**文件位置。** 宿主先查找程序旁的 `software.viconf`，仅在文件不存在时选用同目录的 `toolbox.viconf`。调用方显式传入 `VICore::loadSoftwareConfig(path)` 或兼容入口 `loadToolbox(path)` 时只读取指定的 `.viconf`，不会自动回退。

**文件校验。** 只读打开 SQLite 文件，检查 `application_id = 0x56494346`（VICF）和结构版本 `user_version`。支持 1 和 2。v1 仍按原六列读取，默认启用并使用宿主工厂，不原地迁移。两版都要求 runtime_version 与运行时一致。

**加载。** 在同一读事务内读取四张表。先读系统设置并核对必填键和 `runtime_version`，再读变量类型表，然后按 `position` 读取分组，最后按分组顺序和组内 `position` 读取节点并解析输入输出 JSON。类型表为空、必填键缺失、节点引用了不存在的分组、组内序号重复、JSON 非法、槽位类型未在类型表中声明，或版本不一致时，拒绝加载。失败不保留半份工具箱快照。

**只读。** 加载成功后关闭数据库连接，后续查询使用内存快照。运行时不提供改写工具箱的接口。首版每个 VICore 实例只允许成功加载一次，重复加载返回错误。更换工具箱需要重新创建 VICore 实例。

**与工程文件的关系。** `.vipro` 仍只保存节点实例的 `type_key`，不保存工具箱路径。打开工程时，若实例的 `type_key` 不在当前工具箱中，按缺失工厂处理：保留占位、允许编辑和保存，禁止执行。
