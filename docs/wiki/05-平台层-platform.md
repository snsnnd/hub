# 05 平台层（platform）

- 类型：Reference
- 读者：后端开发、需要理解错误码来源的人
- 真相源：`src/platform/database.{hpp,cpp}`、`database_audit.cpp`、`observability.{hpp,cpp}`、`crypto.{hpp,cpp}`、`instance_lock.{hpp,cpp}`、`process.{hpp,cpp}`
- 最后核对：2026-12-07（schema 15）

平台层是被所有业务模块依赖的“最小基础设施”：SQLite 访问、密码与令牌、时间、进程锁、同步子进程。它不含任何业务概念，也不 include Drogon。

## 1. 组件关系

```mermaid
flowchart LR
    APP["Application"] --> DB["platform::Database"]
    APP --> LOCK["platform::InstanceLock"]
    APP --> CR["platform::crypto 函数"]
    ID["identity::Store"] --> DB
    PJ["project::Store"] --> DB
    RP["repository::GitService"] --> PR["platform::RunProcess"]
    PR --> GIT[("git / git-http-backend")]
    ID --> CR
    ID --> ST["platform::Statement"]
    PJ --> ST
    RP --> ST
    DB --> ST
    DB --> SQ[("SQLite 文件")]
    LOCK --> LF[(".hub.lock")]
```

## 2. `platform::Statement`

RAII 包装一条 prepared statement，析构时 `sqlite3_finalize`。不可拷贝。

| 成员 | 签名 | 行为 |
|---|---|---|
| 构造 | `Statement(sqlite3* db, std::string_view sql)` | `sqlite3_prepare_v2`；SQL 长度超过 `INT_MAX` 或准备失败时关闭句柄并抛 `ApiError` |
| `Bind(int, std::string_view)` | 文本参数 | `sqlite3_bind_text64(..., SQLITE_TRANSIENT, SQLITE_UTF8)`，空串绑定为 `""` 而非 NULL |
| `Bind(int, std::int64_t)` | 整数参数 | `sqlite3_bind_int64` |
| `Step()` | `bool` | `SQLITE_ROW → true`；`SQLITE_DONE → false`（并置 `done_`）；其他 → `Fail` |
| `Text(int)` | `std::string` | 读取文本列，NULL 返回空串 |
| `Int64(int)` | `std::int64_t` | 读取整数列 |

限制：没有 `Bind` NULL、double、blob 的重载；当前表字段全部 `NOT NULL`，因此够用。新增可空列时必须先扩展此 API。

## 3. `platform::Database`

| 成员 | 签名 | 行为 |
|---|---|---|
| 构造 | `Database(const std::filesystem::path&)` | 打开/创建库，设置 PRAGMA，执行迁移；失败抛 503 |
| `WithConnection<F>(F&&)` | 模板，返回 `decltype(auto)` | 持 `std::recursive_mutex` 后把 `sqlite3*` 交给回调 |
| `Transaction(const std::function<void()>&)` | 无返回值 | `BEGIN IMMEDIATE` → work → `COMMIT`；异常则 `ROLLBACK` 并重抛 |
| `Ping()` | `bool` | `SELECT 1`，用于就绪检查 |
| `Fts5Available()` | `bool` | 建临时 FTS5 表（trigram 分词）再删除；失败返回 false |
| `AppendEvent(const DomainEvent&)` | outbox + 独立 audit | 复用调用者事务；无事务时把两次 INSERT 放入一个事务 |
| `AppendAudit(const AuditEvent&)` | 审计元数据 | 仅 INSERT，不存 payload/凭据；可参与调用方事务 |
| `ListAudit(const AuditQuery&)` | 只读分页 | 按 sequence 递增、快照上界、四字段精确筛选 |

私有 `Execute(std::string_view)` 只用于 PRAGMA、DDL 和事务控制；**业务参数一律走 `Statement::Bind`**。审计查询仅从固定列名集合拼接可选条件，绝不拼接用户参数值。

### 3.1 连接与锁

```cpp
template<class F>
decltype(auto) WithConnection(F&& function) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    return std::forward<F>(function)(database_);
}
```

- 递归锁允许“事务内再调用 `WithConnection`”（`AppendEvent` 正是这种用法）。
- 锁是**进程级**的：4 个工作线程的数据库操作完全串行。
- 连接还开了 `SQLITE_OPEN_FULLMUTEX`，形成双重保护；不会因此获得并行度。
- 禁止在持锁期间做网络/子进程等待。Git 路径已遵守该规则：`Database` 锁只在短查询/事务内持有，`git-http-backend` 在锁外执行。

### 3.2 事务语义

```cpp
Transaction([&] {
    projects.Insert(project);
    identities.GrantOwner(actor.id, project.id);
    Event("ProjectCreated", project, actor);
});
```

- 事务体是 `std::function<void()>`，异常类型不限；任何异常都会回滚。
- `BEGIN IMMEDIATE` 立即抢写锁，读-改-写场景不会出现“升级锁失败”。
- **不可嵌套**：事务内调用 `Transaction` 会得到 SQLite 错误并映射为 503。
- 事务内不要做 scrypt、JSON 大对象解析等耗时操作；应用层已把密码计算放在事务外。

### 3.3 迁移

见 [04-数据模型与持久化](04-数据模型与持久化.md)。按 1→12 叠加；v1—v11 迁移保持原样，v7 新增独立 `audit_events`，v8 新增 service account/Agent token，v9 新增 Job/Runner，v10 扩展 service-account 权限和 Agent 写 scope，v11 增加 Runner platform 能力，v12 增加 Job service-account actor 与专用 scopes；库版本高于 12 时拒绝启动（503 `SCHEMA_VERSION_UNSUPPORTED`）。

### 3.4 就绪探测

`Fts5Available` 每次调用都会：

```sql
CREATE VIRTUAL TABLE temp.hub_fts_probe USING fts5(content, tokenize='trigram');
DROP TABLE temp.hub_fts_probe;
```

它同时验证“FTS5 模块可用”和“trigram 分词器可用”。失败时吞掉异常并再尝试 `DROP TABLE IF EXISTS`，返回 false——因此 `/health/ready` 永远不会因探测本身返回 500。

### 3.5 事件写入

```sql
INSERT INTO outbox_events(id,type,aggregate_id,aggregate_version,actor_id,occurred_at,payload_json)
VALUES(?,?,?,?,?,?,?)
```

`AppendEvent` 在同一事务内另外 INSERT 一条独立 `audit_events`：action=事件 type、target=aggregate_id、actor=事件 actor_id、outcome=success、request_id=线程请求上下文。**不复制 payload_json**，也不把 outbox 作为审计查询源。已有业务事务中失败会一起回滚；无外层事务时只保证 outbox/audit 两次 INSERT 原子，业务写入仍必须由调用者放进同一事务。历史 outbox 不回填审计。

### 3.6 请求上下文、JSON Lines 与指标

`RequestScope` 保存/恢复线程局部 `RequestContext`，工作线程每个请求建立作用域；认证成功后填充 actor_id。嵌套作用域、线程复用不会把 HTTP request_id 带到下一个请求。HTTP 使用服务端生成 UUID（不信任来访 X-Request-Id），响应头、错误封套、日志和在线审计使用同一个值。离线/系统操作可为空。

`LogEvent` 在 stderr 每次输出一行 JSON（timestamp/level/event/request_id/actor_id + 白名单元数据），互斥写入、转义控制字符；异常不会改变业务结果。覆盖 HTTP 完成/拒绝/ApiError/未知异常、启动停止、Git/process 失败。禁止传入 token、密码、Authorization、请求体、原始 URL/查询、Git pack、附件正文、进程参数和 stdout/stderr；错误只记固定 code，不记 `what()`。既有命令行/框架人类诊断输出仍保留，不能假设整个 stderr 都是 JSON。

Git hook 使用 `<data-dir>/logs/hooks.jsonl` 文件 sink（由 HUB_DB_PATH 定位）；失败时丢弃 JSON 日志，绝不回退到 hook stderr，避免日志进入 Git CGI/sideband。原先的 hook 拒绝文案、输入和退出状态不变；HUB_REQUEST_ID 是可选环境项，旧 hook 调用兼容。

`PrometheusMetrics()` 使用内存锁保护固定集合：`hub_http_requests_total{transport,status_class}`、`hub_http_request_duration_seconds` histogram（含排队）、`hub_http_inflight_requests`、`hub_queue_rejections_total{queue}`、`hub_process_failures_total`。transport 固定 api/git/health/metrics/other，status_class 为 1xx—5xx/other，queue 为 api/git。没有 user/repository/request/path labels；重启归零，hook 子进程的内存指标不并入主服务进程。`RunProcess` 对非零退出、超时、输出超限、启动异常记失败；部分 Git 探测使用非零作为正常判定，因此该数值不是业务故障数。无第三方日志/指标依赖。

## 4. `platform::InstanceLock`

| 平台 | 实现 | 冲突错误 |
|---|---|---|
| Windows | `CreateFileW(..., share mode 0, OPEN_ALWAYS)` | `ERROR_SHARING_VIOLATION` / `ERROR_LOCK_VIOLATION` → 409 `INSTANCE_IN_USE` |
| POSIX | `open(O_RDWR|O_CREAT|O_CLOEXEC, 0600)` + `flock(LOCK_EX|LOCK_NB)` | `EWOULDBLOCK`/`EAGAIN` → 409 `INSTANCE_IN_USE` |

- RAII：析构时关闭句柄/文件描述符，锁自动释放。
- 只保证**单机单数据目录**互斥；NFS/SMB 上不可靠（`docs/02 §5.4`）。
- 锁文件保留在磁盘上属正常现象，不是残留进程。

## 5. 同步子进程（`platform::RunProcess`）

`GitService` 用它在不经过 shell 的前提下调用官方 Git。签名：

```cpp
struct ProcessOptions {
    std::vector<std::string> arguments;              // argv[0] 为可执行文件
    std::map<std::string, std::string> environment;  // 覆盖继承环境中的同名项
    std::string_view input;                          // 写入 stdin 后关闭
    std::size_t max_output{1024 * 1024};             // stdout+stderr 合计上限
    std::chrono::milliseconds timeout{30000};
    std::filesystem::path working_directory;
    const std::atomic<bool>* cancellation{};          // 可选；生命周期覆盖 RunProcess
};

struct ProcessResult { int exit_code; std::string output; std::string error; };
ProcessResult RunProcess(const ProcessOptions& options);
```

| 平台 | 启动 | 超时/超限/取消及退出清理 |
|---|---|---|
| POSIX | `posix_spawnp` + 独立 process group + 三组 pipe + stdin/stdout/stderr 独立线程 | 对整个进程组 `SIGKILL`；忽略 `SIGPIPE`；主进程正常退出也清理仍持有管道的后台子进程 |
| Windows | `CreateProcessW(CREATE_SUSPENDED)` + UTF-8→UTF-16 参数引用 + 自定义环境块 + 仅继承三路管道句柄 | 先加入带 `KILL_ON_JOB_CLOSE` 的 Job Object 再恢复执行；`TerminateJobObject` 清理整棵树，无法分配 Job 时失败关闭，不退回不受控执行 |

约定：

- **没有 shell 拼接**，参数按数组传递，避免注入与引号问题。
- 继承当前环境后应用覆盖项，因此 Git hook 能拿到服务进程注入的 `HUB_*` 与 `GIT_DIR`。
- 输出超限/超时抛 503 `PROCESS_OUTPUT_LIMIT` / `PROCESS_TIMEOUT`；无法启动抛 `PROCESS_UNAVAILABLE`；取消标记触发 `PROCESS_CANCELED`（启动前及执行中均检查）。
- Runner 将 heartbeat 的取消状态直接传给当前 step，并用 RAII 停止和 join heartbeat；日志/制品/JSON 等异常也不会留下 joinable 线程。
- `platform/runner_paths.hpp` 对 pipeline/artifact 相对路径实施跨平台一致的 Windows 安全规则：拒绝盘符、UNC、ADS 冒号、反斜杠、设备名、尾随点/空格及控制字符。Runner 收集制品时另外拒绝符号链接，并核对解析后的真实路径仍在 workspace 内。
- Runner 仍是**受信任构建执行器，不是恶意代码沙箱**：Job/process group 不隔离文件系统、网络或凭据，主动脱离 POSIX 进程组的程序不在其保障范围；路径检查也不是针对并发恶意改写的原子沙箱。仅运行可信仓库，Runner 使用专用低权限账户。源码提取依赖 PATH 上的 `tar`，argv 步骤不隐式调用 `cmd.exe`/PowerShell；脚本请显式指定解释器。
- `hub-process` 是不依赖 shell 的跨平台回归测试，覆盖 argv/空参数/引号/环境/cwd、取消/超时/输出超限及持有三路管道的后代清理；`hub-runner-lifecycle` 覆盖当前 step 取消和 heartbeat 异常 join。在 Windows 的 MSVC/vcpkg 开发环境运行 `cmake --preset windows-msvc-debug`、`cmake --build --preset windows-msvc-debug`，再运行 `ctest --preset windows-msvc-debug -R "hub-(process|runner-lifecycle)"`。
- **Windows 原生尚未验证**：本轮环境实际为 WSL Linux；Windows Job Object、MSVC 编译和 Git for Windows/tar 必须在 Windows CI/本机独立验收，不能把 Linux 测试通过当成 Windows 已支持。
- 该函数是**阻塞**的：调用方不得同时持有 `Database` 的锁。`GitService` 只在仓库互斥内调用它，不持有数据库连接。

## 6. 密码与令牌（`platform::crypto`）

| 函数 | 输入 | 输出 | 说明 |
|---|---|---|---|
| `NewId()` | — | 36 字符 UUID | 16 随机字节，置 version=4、variant=10xx |
| `NewToken()` | — | 64 字符 hex | 32 随机字节，256 bit 熵 |
| `TokenDigest(token)` | 任意字符串 | 64 字符 hex | SHA-256，用于会话主键 |
| `HashPassword(pw)` | 密码 | `scrypt$32768$8$1$<salt32hex>$<key64hex>` | 16 字节随机盐，32 字节密钥 |
| `VerifyPassword(pw, encoded)` | 密码 + 编码串 | `bool` | 严格校验格式，`CRYPTO_memcmp` 定时安全比较 |
| `NowMs()` | — | 毫秒时间戳 | `system_clock` |
| `FormatTime(ms)` | 毫秒 | `YYYY-MM-DDTHH:MM:SS.mmmZ` | UTC，处理负余数 |

### 6.1 scrypt 参数

```cpp
EVP_PBE_scrypt(pw, len, salt, 16, /*N=*/32768, /*r=*/8, /*p=*/1,
               /*maxmem=*/64ULL * 1024 * 1024, key, 32);
```

- 单次约 32 MiB 内存、数十毫秒级开销；`Application` 构造时还会预热一次 dummy hash。
- 参数写死在 `crypto.cpp`，哈希串前缀也写死。**修改参数会导致所有旧哈希验证失败**，没有多参数兼容或重哈希逻辑。
- 密钥与比对结果使用 `OPENSSL_cleanse` 清零。

### 6.2 格式与兼容性

- `VerifyPassword` 要求前缀完全匹配、总长度精确等于 `prefix + 32 + 1 + 64`，且盐/密钥均为**小写**十六进制（`Unhex` 只接受 `0-9a-f`）。
- 任何损坏、截断、大小写不符的哈希都返回 false，不抛异常——避免登录接口因脏数据 500。
- 认证失败与用户不存在共用同一错误（401 `UNAUTHENTICATED`），并通过对不存在的用户也执行一次 scrypt 来削弱时序侧信道（`dummy_hash`）。

## 7. 使用示例

新增一个只读查询的标准写法：

```cpp
std::optional<Thing> Store::Find(const std::string& id) {
    return database_.WithConnection([&](sqlite3* db) -> std::optional<Thing> {
        platform::Statement query(db, "SELECT id,name FROM things WHERE id=?");
        query.Bind(1, id);
        if (!query.Step()) return std::nullopt;
        return Thing{query.Text(0), query.Text(1)};
    });
}
```

新增一个需要原子性的写入：

```cpp
database_.Transaction([&] {
    things.Insert(thing);
    events.AppendEvent(event);
});
```

## 8. 常见陷阱

| 陷阱 | 后果 | 规避 |
|---|---|---|
| 在事务内再开 `Transaction` | 503，整笔回滚 | 用 `WithConnection` 或把逻辑合并到一个事务 |
| `AppendEvent` 放在事务外 | 业务与事件不一致 | 必须与业务写入同事务 |
| 在 `WithConnection` 内做耗时计算 | 阻塞全部数据库访问 | 计算移到锁外，只把写放进去 |
| 依赖 `Text()` 区分 NULL 与空串 | 无法区分 | 需要时扩展 `Statement` |
| 修改 scrypt 参数 | 旧密码全部失效 | 需同时实现参数识别与重哈希 |
| 依赖 `message` 文案 | 文案中英文混用会变 | 只依赖 `code` |
