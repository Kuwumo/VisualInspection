# .vipro 工程存储表设计

**SQLite · 格式版本 v10 · [SW-001 工程存储](features/SW-001-工程存储.md) · [SW-004 节点配置与绑定](features/SW-004-系统工具-文本工具.md)**

每个文件包含一条工程记录。打开和提交前校验行数、UUID v4 以及 UTC 时间。详见 [SW-001](features/SW-001-工程存储.md)。

一个工程对应一个 `.vipro` 文件，使用五张业务表保存工程基础信息、任务、节点和变量。

| 表 | 每行表示 | 唯一标识 | 顺序 |
| --- | --- | --- | --- |
| `project` | 单行工程信息 | `project_id` | 无 |
| `project_metadata` | 一项扩展信息 | `key` | 无 |
| `tasks` | 工程中的一个任务 | `id` 在文件内唯一 | 按 `position` 升序 |
| `task_nodes` | 任务中的一个节点实例 | `(task_id, id)` | 在各自任务内按 `position` 升序 |
| `variables` | 工程、任务或节点的一条变量，可标记为临时 | 所属作用域内的 `id` | 各作用域内按数字 ID 升序 |

工程可以没有任务，任务也可以没有节点。每个节点只属于一个任务。任务和节点重新排序只改变序号，保留 ID。

<a id="vipr-v9"></a>

## VIPR v10 变量表

行为约定见 [SW-001](features/SW-001-工程存储.md)。

| `variables` 字段 | v10 含义 |
| --- | --- |
| `initial_value`（新增） | 所有变量的初始值，供显式重置使用 |
| `value`（沿用） | 所有变量最后一次成功保存的当前值，包括临时变量和节点输出 |
| `is_temporary`（沿用） | 临时标记，与两值持久化规则无关 |
| `is_auto`（新增） | 1 表示节点自动创建，0 表示用户创建 |
| `node_id`、`direction`、`slot`（新增） | 自动变量的所属节点、方向（0 输入、1 输出）和槽位。用户变量三列均为空 |

两值共用 `category`、`type_id` 和下文的编码规则，分别校验类型与范围。仅 Unknown 允许 NULL。自动变量归属节点，以 `task_id + node_id + direction + slot` 唯一定位，沿用变量 ID 供绑定引用。所属槽位和当前引用关系分别记录，切换绑定不改变所有权。节点定义保留默认值配置，变量表保存实际值。

迁移 v9 时按旧 ID 恢复每个自动变量的归属和引用。节点间引用在 `task_nodes.bindings` 中保存为 `{"input":true,"slot":1,"project":false,"nodeId":"detect","id":8}`。来源必须是同任务上游节点的公开输出。非法引用拒绝加载。

迁移 v4～v8 时先沿用原有任务、节点及绑定迁移。普通变量用旧当前值初始化两列，临时变量用旧初始值初始化两列。原有变量保留 ID、作用域和临时标记，默认 `is_auto=0`。缺失的自动变量按槽位规则补齐，无法推断旧工程未保存的输出结果。全部校验通过后，在同一事务内设置 `user_version=10` 并提交。

## 1. 设计选择

| 问题 | 设计决定 | 对使用的影响 |
| --- | --- | --- |
| 任务是否需要独立显示名？ | `name` 允许重复，`id` 为持久 UUID v4。 | 节点和任务变量始终通过 UUID 关联。 |
| 如何确定要创建哪种节点？ | 新增必填的 `type_key`，由宿主按稳定类型标识查找节点工厂。 | 同一种节点可创建多次，也可改显示名。需要宿主提供类型与创建、销毁函数的映射。 |
| 临时变量重开后是否保留？ | 普通和临时变量均恢复已保存的当前值。 | 工程和任务都可定义临时变量，运行中间值不会覆盖初值。 |
| 重新打开后要恢复到什么程度？ | 恢复工程基础信息、任务、节点定义、变量、配置和绑定。 | 先恢复变量，再按作用域和 ID 恢复绑定，最后初始化节点。 |

## 2. 一级字段与存储规则

- **只拆到一级。** 以每张表的一条记录为单位，一个可保存的一级字段对应一列。工程扩展信息沿用键值对，每项占一行。不得把整个任务、节点或变量打包成一个二进制对象。
- **复合字段不展开。** 数组、结构体、枚举等有子字段的值，在所属列中整体保存为一个 `BLOB`。不为子字段增加列、行或子表，不直接复制 C++ 对象内存。
- **独立记录不重复保存。** 任务、节点、变量各有自己的 ID。节点和任务变量通过 `task_id` 关联任务，不再作为二进制列表重复写入任务行。

下表只列持久化字段。除明确标为可空的字段外，其余字段均为 `NOT NULL`。文本按 UTF-8 保存，键、文本 ID 和变量名区分大小写。“非空串”表示不允许 `''`。读取时校验 SQLite 实际存储类型。

### 2.1 工程表 `project`

工程表通过 singleton 约束只允许一行。project_id 为持久 UUID，name 非空且允许重名。author、remarks 可空，沿用元数据接口读写。created_at 和 updated_at 使用 UTC 毫秒时间，旧工程缺少创建时间时保留 NULL。password_hash 和 permissions 预留为 NULL，非空时拒绝打开和覆盖。

扩展表 project_metadata 按非空文本主键 key 保存 TEXT 或 BLOB 类型的 value，保留 description 等未知键的值和类型。

文件路径由工程管理器维护，[VIProjectId](../src/VICore/VIProject.h) 只在当前运行实例中有效，两者均不写入文件。参与任务运算的变量存入 `variables`，不作为工程基础信息保存。

### 2.2 任务表 `tasks`

打开 v4～v7 文件时，原任务键用作显示名，系统在内存中为各任务分配 UUID，并同步更新变量归属。首次保存后 UUID 固定。未保存就重新打开旧文件会重新分配 UUID。

每个 [VIProjectTask](../src/VICore/VIProject.h) 保存一行。`id`、`name` 和 `selected` 来自任务本身，`position` 来自工程中的任务列表。

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `id` | TEXT | `VIProjectTask::id`，供节点和任务变量引用 | 主键，小写 UUID v4 | `'83b139ba-8636-4260-93d5-108dcf10a412'` |
| `name` | TEXT | 任务显示名 | 非空，可重复 | `'inspect'` |
| `position` | INTEGER | `VIProject::tasks` 中的排列序号，从 1 开始 | 正整数，文件内唯一 | `1` |
| `selected` | INTEGER | `VIProjectTask::selected`，1 参与执行，0 跳过 | 仅允许 0 或 1，默认 1 | `1` |

一个文件只包含一个工程，任务无需引用某一项工程基础信息。任务以 `id` 为主键，调整 `position` 不影响节点和变量的归属。取消选中不删除节点或变量。任务运行状态、线程、执行器和变量管理器对象不入库。

### 2.3 节点表 `task_nodes`

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `task_id` | TEXT | 所属任务的 `tasks.id` | 外键，联合主键第 1 列 | `'83b139ba-8636-4260-93d5-108dcf10a412'` |
| `id` | TEXT | `VINodeArgs::id`，节点实例 ID | 非空串，联合主键第 2 列 | `'check'` |
| `position` | INTEGER | 任务内节点的执行序号，从 1 开始 | 正整数，同一任务内唯一 | `2` |
| `name` | TEXT | `VINodeArgs::name`，界面显示名 | 默认 `''`，允许重名 | `'阈值检测'` |
| `type_key` | TEXT | 创建节点时记录的工厂类型标识 | 非空串，可重复 | `'image.threshold'` |
| `config` | TEXT | 节点配置 JSON 对象 | 默认 `{}` | `{"version":1}` |
| `input_defaults` | TEXT | 实例输入默认值 JSON 数组 | 同一槽位最多一项，省略表示无覆盖值 | `[{"slot":1,"default":{"type":"String","value":""}}]` |
| `legacy_inputs` | INTEGER | 保留旧输入布局，独立于 config | 0 或 1 | 旧文本节点使用高槽位时为 1 |
| `bindings` | TEXT | 绑定 JSON 数组，input=true 表示输入，project=true 表示工程作用域 | 同方向槽位唯一，ID 为正整数 | `[{"input":true,"slot":1,"project":true,"id":1}]` |

[VINodeArgs](../src/VIBase/VINodeArgs.h) 提供名称、ID 和运行时资源。创建可保存的节点时，调用 [VITask::createNode](../src/VICore/VITask.h) 除传入创建、销毁函数外，还需传入 `typeKey`。未提供类型键的节点不能保存。函数地址、DLL 绝对路径、预分配内存、日志对象、上下文指针及执行状态均不入库。

### 2.4 变量表 `variables`

每个由变量管理器持有的顶层 [VIVariant](../src/VIBase/VIVariant.h) 保存一行。工程变量由所有任务共享，任务变量仅所属任务可用。两者都可以是临时变量。以下示例对应同一个任务变量 `threshold`。

| 一级字段 | SQLite 存储类型 | 来源与含义 | 约束 | 示例 |
| --- | --- | --- | --- | --- |
| `is_project` | INTEGER | `isProjectVariable()`，是否为工程变量 | 0 否，1 是 | `0` |
| `is_node` | INTEGER | `isNodeVariable()`，是否为节点变量 | 节点变量的 `task_id`、`node_id` 均必填 | `0` |
| `is_task` | INTEGER | `isTaskVariable()`，是否为任务变量 | 0 否，1 是 | `1` |
| `task_id` | TEXT，可空 | `taskId()`，所属任务 ID | 工程变量必须为 `NULL`；任务变量必须引用 `tasks.id` | `'83b139ba-8636-4260-93d5-108dcf10a412'` |
| `id` | TEXT | `id()`，变量的数字 ID | 正整数的规范十进制串，作用域内唯一 | `'1'` |
| `name` | TEXT | `name()`，变量名称 | 非空串，作用域内唯一 | `'threshold'` |
| `category` | INTEGER | `category()`，类型类别 | 1 为基础类型，2 为复杂类型，必须与 `type_id` 匹配 | `1` |
| `type_id` | INTEGER | `type()`，具体的 [VITypeId](../src/VIBase/VIType.h) 编号 | 仅允许下表列出的类型 | `5`（`Int32`） |
| `is_temporary` | INTEGER | 临时变量标记 | 0 为普通变量，1 为临时变量，默认 0 | `0` |
| `value` | 按类型存储，可空 | 所有变量的当前值 | 仅 `Unknown` 允许 `NULL`；复合值整体存为 `BLOB` | `128` |

`is_project`、`is_task` 和 `is_node` 必须恰有一个为 1，不保存无归属对象。`is_temporary` 独立于归属标记，不改变变量归属。

`value` 是变量的实际数据，不是 `VIVariant::data` 指针。`parent` 指针、管理器内部归属对象和运行时地址不入库。`byte_length()` 是计算结果，不单独存列。

同一作用域内，普通变量和临时变量共用 ID 和名称空间。不同任务之间、工程与任务之间都允许同名或同 ID。SQLite 的唯一约束允许多个 `NULL`，因此唯一索引用 `COALESCE(task_id, '')` 和 `COALESCE(node_id, '')` 代表归属；任务 ID 禁止为空串，不会与工程作用域冲突。

[VIVariableManager](../src/VICore/VIVariableManager.h) 使用 `uint64_t` ID，范围超过 SQLite 有符号整数。以无前导零的十进制文本保存，应用校验范围为 `1` 至 `18446744073709551615`。按 `length(id), id` 排序可还原数字顺序。

### 2.5 变量 `value` 列的存储类型

下表说明同一列如何按类型读写，不增加子字段。基础类型的 `category = 1`，复杂类型的 `category = 2`。

| `type_id` | 变量类型 | SQLite 存储类型 | 读写规则 |
| --- | --- | --- | --- |
| 0 | `Unknown` | NULL | 无值，与空字符串、空二进制区分 |
| 1–7 | `Int8`、`UInt8`、`Int16`、`UInt16`、`Int32`、`UInt32`、`Int64` | INTEGER | 保存整数，读写时校验对应类型的取值范围 |
| 8 | `UInt64` | TEXT | 保存无符号十进制串，允许 `0`，避免有符号整数溢出 |
| 9、10 | `Float`、`Double` | REAL / BLOB | 常规数值直接存储；非有限值和负零用 4 或 8 字节 IEEE 754 小端二进制保留原始位模式 |
| 11 | `Bool` | INTEGER | `0` 为假，`1` 为真 |
| 12 | `String` | TEXT / BLOB | UTF-8 文本按实际字节长度读写，保留内嵌零字节；非 UTF-8 字节串原样存为二进制 |
| 13 | `Char` | INTEGER | 单字节按无符号值 `0` 至 `255` 保存 |
| 100 | `Array` | BLOB | 整个数组序列化为一份二进制数据 |
| 101 | `Struct` | BLOB | 整个结构体的字节载荷原样保存 |
| 102 | `Enum` | BLOB | 枚举定义和选中下标整体序列化，确保数值重复时仍能还原原选项 |

数组和枚举使用带版本、显式长度的小端二进制编码，本文不展开内部布局。首期不支持 `Custom`。`project_metadata.value` 和 `variables.value` 在建表时不声明固定类型，避免 SQLite 把数字文本自动转为数值。写入时按上表绑定，读取时按实际存储类型和字段约定校验。

## 3. 新文件建表 SQL

以下脚本用于初始化空库。示例工程名在实际保存时由应用绑定参数传入。每次打开连接后，在开启事务前执行 `PRAGMA foreign_keys = ON`。

```sql
PRAGMA foreign_keys = ON;
BEGIN IMMEDIATE;

CREATE TABLE project (
    singleton     INTEGER NOT NULL DEFAULT 1 UNIQUE CHECK (singleton = 1),
    project_id    TEXT NOT NULL PRIMARY KEY CHECK (length(project_id) = 36),
    name          TEXT NOT NULL CHECK (length(name) > 0),
    author        TEXT,
    created_at    TEXT,
    updated_at    TEXT NOT NULL,
    remarks       TEXT,
    password_hash TEXT DEFAULT NULL,
    permissions   TEXT DEFAULT NULL
);

CREATE TABLE project_metadata (
    key   TEXT NOT NULL PRIMARY KEY CHECK (typeof(key) = 'text' AND key <> ''),
    value NOT NULL CHECK (typeof(value) IN ('text', 'blob'))
);

CREATE TABLE tasks (
    id         TEXT NOT NULL PRIMARY KEY CHECK (id <> ''),
    name       TEXT NOT NULL CHECK (name <> ''),
    position   INTEGER NOT NULL UNIQUE
               CHECK (typeof(position) = 'integer' AND position > 0),
    selected   INTEGER NOT NULL DEFAULT 1 CHECK (selected IN (0, 1))
);

CREATE TABLE task_nodes (
    task_id  TEXT NOT NULL,
    id       TEXT NOT NULL CHECK (id <> ''),
    position INTEGER NOT NULL
             CHECK (typeof(position) = 'integer' AND position > 0),
    name     TEXT NOT NULL DEFAULT '',
    type_key TEXT NOT NULL CHECK (type_key <> ''),
    config TEXT NOT NULL DEFAULT '{}',
    bindings TEXT NOT NULL DEFAULT '[]',
    input_defaults TEXT NOT NULL DEFAULT '[]',
    legacy_inputs INTEGER NOT NULL DEFAULT 0 CHECK(legacy_inputs IN (0,1)),
    PRIMARY KEY (task_id, id),
    UNIQUE (task_id, position),
    FOREIGN KEY (task_id) REFERENCES tasks(id) ON DELETE CASCADE
);

CREATE TABLE variables (
    is_project   INTEGER NOT NULL CHECK (is_project IN (0, 1)),
    is_task      INTEGER NOT NULL CHECK (is_task IN (0, 1)),
    is_node      INTEGER NOT NULL DEFAULT 0 CHECK (is_node IN (0, 1)),
    task_id      TEXT REFERENCES tasks(id) ON DELETE CASCADE,
    id           TEXT NOT NULL CHECK (
                     typeof(id) = 'text' AND instr(id, char(0)) = 0
                     AND id GLOB '[1-9]*' AND id NOT GLOB '*[^0-9]*'
                     AND (length(id) < 20 OR (length(id) = 20 AND id <= '18446744073709551615'))
                 ),
    name         TEXT NOT NULL CHECK (typeof(name) = 'text' AND name <> ''),
    category     INTEGER NOT NULL,
    type_id      INTEGER NOT NULL CHECK (typeof(type_id) = 'integer'),
    is_temporary INTEGER NOT NULL DEFAULT 0 CHECK (is_temporary IN (0, 1)),
    value,
    initial_value,
    is_auto INTEGER NOT NULL DEFAULT 0 CHECK(is_auto IN (0,1)),
    node_id TEXT,
    direction INTEGER,
    slot INTEGER,
    CHECK (is_project + is_task + is_node = 1),
    CHECK ((is_project = 1 AND task_id IS NULL)
        OR (is_project = 0 AND typeof(task_id) = 'text' AND task_id <> '')),
    CHECK ((is_node = 0 AND is_auto = 0 AND node_id IS NULL AND direction IS NULL AND slot IS NULL)
        OR (is_node = 1 AND is_auto = 1 AND typeof(node_id) = 'text' AND node_id <> ''
            AND direction IS NOT NULL AND direction IN (0,1) AND typeof(slot) = 'integer' AND slot BETWEEN 0 AND 255)),
    FOREIGN KEY (task_id, node_id) REFERENCES task_nodes(task_id, id) ON DELETE CASCADE,
    UNIQUE (task_id, node_id, direction, slot),
    CHECK ((category = 1 AND type_id BETWEEN 0 AND 13)
        OR (category = 2 AND type_id IN (100, 101, 102))),
    CHECK (
           (type_id = 0 AND value IS NULL)
        OR (type_id BETWEEN 1 AND 7 AND typeof(value) = 'integer')
        OR (type_id = 8 AND typeof(value) = 'text')
        OR (type_id IN (9, 10) AND typeof(value) = 'real')
        OR (type_id = 9 AND typeof(value) = 'blob' AND length(value) = 4)
        OR (type_id = 10 AND typeof(value) = 'blob' AND length(value) = 8)
        OR (type_id = 11 AND typeof(value) = 'integer' AND value IN (0, 1))
        OR (type_id = 12 AND typeof(value) IN ('text', 'blob'))
        OR (type_id = 13 AND typeof(value) = 'integer' AND value BETWEEN 0 AND 255)
        OR (category = 2 AND typeof(value) = 'blob')
    )
);

CREATE UNIQUE INDEX variables_owner_id ON variables (COALESCE(task_id, ''), COALESCE(node_id, ''), id);
CREATE UNIQUE INDEX variables_owner_name ON variables (COALESCE(task_id, ''), COALESCE(node_id, ''), name);
CREATE INDEX variables_task ON variables (task_id);
INSERT INTO project (project_id,name,created_at,updated_at)
VALUES ('63d3f86b-00fd-4d00-b39f-07ca7c454bed','瓶盖检测','2026-12-21T08:30:00.000Z','2026-12-21T08:30:00.000Z');
PRAGMA application_id = 0x56495052;
PRAGMA user_version = 10;
COMMIT;
```

SQL 检查归属、类别及值的存储类型。应用还需检查各整数的范围、`UInt64` 的十进制格式以及二进制内容能否按对应类型还原。`variables_task` 用于按任务加载变量和检查外键。删除任务时级联删除该任务的节点和变量，工程变量与其他任务的变量不受影响。

## 4. 示例与读取结果

在上面的空工程中增加描述、两个任务及其节点。变量示例同时展示可直接查询的基础值和不展开的结构体值。

```sql
BEGIN IMMEDIATE;
INSERT INTO project_metadata (key, value) VALUES ('description', '检测瓶盖是否缺失');

INSERT INTO tasks (id, name, position, selected) VALUES
    ('83b139ba-8636-4260-93d5-108dcf10a412', 'inspect', 1, 1),
    ('6d33b457-ea44-42a9-a2a8-c77c0a7a355e', 'debug', 2, 0);

INSERT INTO task_nodes (task_id, id, position, name, type_key) VALUES
    ('83b139ba-8636-4260-93d5-108dcf10a412', 'camera', 1, '采集图像', 'camera.capture'),
    ('83b139ba-8636-4260-93d5-108dcf10a412', 'check',  2, '阈值检测', 'image.threshold'),
    ('6d33b457-ea44-42a9-a2a8-c77c0a7a355e',   'camera', 1, '调试采集', 'camera.capture');

INSERT INTO variables
    (is_project, is_task, task_id, id, name, category, type_id, is_temporary, value, initial_value)
VALUES
    (1, 0, NULL,      '1', 'count',     1,   5, 0, 10, 0),
    (0, 1, '83b139ba-8636-4260-93d5-108dcf10a412', '1', 'threshold', 1,   5, 0, 140, 128),
    (0, 1, '83b139ba-8636-4260-93d5-108dcf10a412', '2', 'matched',   1,  11, 1, 1, 0),
    (0, 1, '83b139ba-8636-4260-93d5-108dcf10a412', '3', 'region',    2, 101, 0, X'01000200', X'01000200');
COMMIT;

SELECT project_id,name,author,created_at,updated_at,remarks FROM project;
SELECT key, value FROM project_metadata;
SELECT is_project, is_task, task_id, id, name, category, type_id, is_temporary, value, initial_value
FROM variables ORDER BY task_id, length(id), id;

SELECT t.id AS task_id, t.position AS task_position, t.selected,
       n.id AS node_id, n.position AS node_position, n.name, n.type_key
FROM tasks AS t
LEFT JOIN task_nodes AS n ON n.task_id = t.id
ORDER BY t.position, n.position;
```

打开工程后，任务列表依次为 `inspect`、`debug`。只有 `inspect` 被选中，其节点顺序为采集图像、阈值检测。实际执行还需要相应的节点工厂、参数和绑定。`debug` 的节点仍保留。查询使用左连接，空任务也会返回一行，此时节点列为 `NULL`。

两个任务都能访问工程变量 `count`（`Int32`，值为 10）。其余三个变量仅属于 `inspect`：

- `threshold` 的 `value` 是整数 `128`，可直接查询，无需解码。
- `matched` 是临时变量，初始值为 `false`，当前值为 `true`，重开后仍为 `true`。
- `region` 是结构体，`value` 只保存一份四字节的示例数据 `X'01000200'`，不为内部成员建列。

## 5. 工程读写

**文件校验。** 检查 `application_id = 0x56495052`（VIPR）和版本 4～10。只读打开 v4 时按空配置和空绑定恢复。v5 继续读取已有配置和绑定。两者都没有实例默认值。旧文本节点已使用 250～255 号输入时保留旧布局。首次保存时在写事务内补齐缺少的列并升级至 v10。需要兼容旧程序时应先另存副本。

**修改标记。** 工程基础信息、变量定义、初始值或当前值发生变化时，标记工程已修改。空闲时对比快照，包括节点直接写入的临时变量。

**保存。** 在任务空闲时校验工程数据，再开启 `BEGIN IMMEDIATE`。原地保存更新工程行，按键更新扩展信息，仅删除明确移除的可选键。另存为时用源工程的完整键值集合（含未识别键）替换目标集合，不保留目标独有的键。

先清空变量和节点，再重写任务，最后写入节点和变量。任务和节点序号按各自列表从 1 重新编号，读入时允许有间隔。`name` 和外键检查通过后提交；任一步失败则回滚，保留未保存标记。

**加载。** 在同一读事务内读取五张表。先恢复工程基础信息和任务，再将变量按归属载入各自的变量管理器，最后按任务内序号恢复节点。变量类型不支持、载荷与类型不符或所属任务不存在时，拒绝加载并报告变量 ID 和归属。

**变量恢复。** 现有 `VIVariableManager::create()` 自动分配 ID，不能直接还原有缺口的 ID 序列。加载时需保留原 ID，各作用域从已有最大 ID 的下一个值继续分配，空表从 1 开始，溢出时拒绝新增。临时变量的配置初值需与运行值分开维护。

**节点恢复。** 打开前用 `VIProjectManager::registerNodeType()` 注册节点工厂。`VIProjectTask::nodes` 保存有序的节点定义，节点增删、改名和排序时同步更新并标记工程已修改。找不到 `type_key` 对应的工厂时保留占位和原始定义，`VITask::missingNodeWarnings()` 返回任务 ID、节点 ID 和缺失类型键。受影响任务不能执行，仍可编辑和保存。
