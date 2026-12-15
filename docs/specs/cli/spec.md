# CLI 命令行客户端 — 实施规格（Spec）

状态：已批准并实施完成（2026-12-04，Debug/Release/ASAN 全绿）
范围切片：新增 `hub-cli` 可执行文件，覆盖管理运维、浏览查询、代码操作三类能力
基线（历史切片）：Hub 0.3.0，schema 4，OpenAPI 0.4.0（32 path，本片不新增 HTTP 端点）。当前整合版本见 [Wiki README](../../wiki/README.md) 与 [接口实施契约](../../15-接口实施契约.md)。

## 1. 目标

让工程师与后续 Agent 不必手写 `curl` 就能完成日常操作：登录、健康检查、账号/团队/授权运维、工程与仓库管理、仓库历史浏览，以及 clone/fetch/push。

硬约束：

1. `hub-cli` **只通过 HTTP 调用 `api/openapi.json` 声明的接口**，不直连 SQLite、不读 `<data>/` 目录、不占实例锁。
2. 因此 `hub-cli` 目标**不链接 `hub_core`**（`hub_core` 才带 SQLite/OpenSSL），只链接 Drogon 的 HTTP 客户端与 jsoncpp；编译期就没有访问数据库的能力。
3. 代码操作不做自研 Git 协议：clone/fetch/push 调官方 `git` 子进程，认证复用「Basic，password=会话令牌」的既有口径。
4. 现有离线运维工具 `hub-admin`（`init`/`repository reconcile`/`repository purge`）保持不变；两者职责不重叠：`hub-admin` 停服直连数据目录，`hub-cli` 在线走 API。

## 2. 已定稿决策

| 决策点 | 结论 | 理由 |
| --- | --- | --- |
| 实现形态 | C++ 新增 `apps/cli_main.cpp` → 目标 `hub-cli`，链接 `Drogon::Drogon` | 与后端同栈，无运行时依赖；不引入 Python 运行时要求 |
| HTTP 客户端 | `drogon::HttpClient`，每次调用同步发送（回调 + `future`），默认 30 秒超时 | 复用已有依赖，正确处理分块/保持连接，不自写 HTTP 解析 |
| 凭据存储 | 配置文件 `0600` + 环境变量覆盖；命令行 `--token` 最高优先 | 日常免重复登录，同时支持 CI/一次性调用 |
| 输出 | 默认人类可读（表格 / `key: value`），`--json` 原样输出服务端 JSON | 人看得懂，脚本可预测 |
| 命令分组 | `auth`/`health`/`user`/`team`/`grant`/`service-account`/`runner`/`release`/`environment`/`deployment`/`project`/`repo`/`attachment`/`git` + `help` | 按使用场景分组，动词在后 |
| 版本推进 | 所有需要 `If-Match` 的写操作默认先 `GET` 取 `ETag`，可用 `--version N` 覆盖 | 命令行无法持有上一次响应的头，隐式读-改-写更实用；`--version` 供脚本做 CAS |
| 分页 | 只取一页，打印 `next_cursor` / `next_offset` 提示；不做自动翻页 | 行为确定、输出可预测 |
| 密码输入 | 只从 stdin 读一行（`--password-stdin`），永不进 argv | 与 `hub-admin init` 口径一致 |
| Git 认证 | 临时 URL `http://hub:<token>@<host>:<port>/git/<id>.git` 传给 git 子进程；clone 结束后把 `origin` 改回无凭据地址 | 不落盘令牌到 `.git/config`；argv 暴露与既有 Git 用法同级（私网可接受） |
| Git 输出 | 子进程 stdin/stdout/stderr 直通；git 非零退出码原样返回 | 不吞 git 的进度与报错 |

## 3. 命令契约

调用形态：

```text
hub-cli [全局选项] <组> <命令> [参数与选项]
hub-cli help [组]
hub-cli --version
```

### 3.1 全局选项

| 选项 | 环境变量 | 说明 |
| --- | --- | --- |
| `--server URL` | `HUB_URL` | 服务地址，缺协议时补 `http://`；优先级：命令行 > 环境 > 配置文件 |
| `--token TOKEN` | `HUB_TOKEN` | 会话令牌；优先级：命令行 > 环境 > 配置文件 |
| `--config PATH` | `HUB_CONFIG` | 配置文件路径，默认见 §5 |
| `--json` | — | 输出服务端原始 JSON（2 空格缩进不生效，保持原样），`204` 不输出正文 |
| `--timeout SECONDS` | — | 单次 HTTP 超时，1—300，默认 30 |
| `-h`, `--help` | — | 帮助；`hub-cli help <组>` 等价 |
| `version`（子命令） | — | 打印 `hub-cli 0.1.0`；命令级 `--version N` 只表示实体版本/ETag，不是 CLI 版本 |

未知选项、未知命令、缺少必需选项、互斥选项同时出现，一律本地报错退出 2，不发请求。

### 3.2 管理运维

| 命令 | HTTP | 说明 / 选项 |
| --- | --- | --- |
| `auth login --username U --password-stdin` | `POST /api/v1/auth/login` | 密码读 stdin；成功后写配置并打印用户名与过期时间 |
| `auth logout` | `POST /api/v1/auth/logout` | 先尽力吊销会话，再清除本地令牌；吊销失败仅告警，仍视为登出成功 |
| `auth whoami` | `GET /api/v1/me` | 打印 `id/username/is_admin/active/version` |
| `health` | `GET /health/live`、`/health/ready` | 免认证；`ready` 为 `not_ready` 时打印各字段并以 1 退出 |
| `user list [--limit N] [--cursor C]` | `GET /api/v1/users` | 需管理员 |
| `user create --username U` | `POST /api/v1/users` | 密码读 stdin；创建的是非管理员 |
| `user get <id>` | `GET /api/v1/users/{id}` | |
| `user update <id> [--username U] [--admin BOOL] [--active BOOL] [--version N]` | `PATCH /api/v1/users/{id}` | 至少给一个字段；`BOOL` 接受 `true/false` |
| `user delete <id> [--version N]` | `DELETE /api/v1/users/{id}` | |
| `user reset-password <id> [--version N]` | `POST /api/v1/users/{id}/password` | 密码读 stdin |
| `user revoke-sessions <id> [--version N]` | `POST /api/v1/users/{id}/sessions/revoke` | |
| `team list [--limit N] [--cursor C]` | `GET /api/v1/teams` | |
| `team create --name N [--description D]` | `POST /api/v1/teams` | |
| `team get <id>` | `GET /api/v1/teams/{id}` | |
| `team update <id> [--name N] [--description D] [--version N]` | `PATCH /api/v1/teams/{id}` | |
| `team delete <id> [--version N]` | `DELETE /api/v1/teams/{id}` | |
| `team members list <team>` | `GET /api/v1/teams/{id}/members` | 同时打印 `team_version` |
| `team members add <team> <user> [--version N]` | `PUT /api/v1/teams/{id}/members/{user_id}` | 版本取团队 `ETag` |
| `team members remove <team> <user> [--version N]` | `DELETE /api/v1/teams/{id}/members/{user_id}` | 同上 |
| `grant list --project P [--limit N] [--cursor C]` | `GET /api/v1/projects/{id}/grants` | |
| `grant add --project P (--user U \| --team T) --role R` | `POST /api/v1/projects/{id}/grants` | `R` ∈ owner/maintainer/developer/reporter/viewer；`--user`/`--team` 二选一 |
| `grant remove --project P <grant-id>` | `DELETE /api/v1/grants/{id}` | 版本通过列出该工程授权反查；未找到则 4 退出 |

### 3.2.1 服务账号与 Runner 生命周期（schema 14 整合）

仅人类管理员管理，Agent/Runner 凭据不具备生命周期权限（403）。所有条件写复用现有 ETag/`--version N`：省略版本时先 GET 实体，不重试版本冲突；token 操作用账号 ETag。轮换与全撤销不发送正文，原样输出既有平铺凭据响应，不写本地配置。

| 命令 | HTTP | 约束 |
| --- | --- | --- |
| `service-account update <id> [--name N] [--description TEXT] [--active true\|false] [--version N]` | `PATCH /api/v1/service-accounts/{id}` | 非空更新；停用永久全撤销，重新启用不复活 |
| `service-account revoke-tokens <id> [--version N]` | `POST .../{id}/tokens/revoke` | 返回更新账号，版本推进 |
| `service-account token rotate <account> <token> [--version N]` | `POST .../{id}/tokens/{tokenId}/rotate` | 新 token ID + 撤销旧 token；原 name/scopes/资源/expires_at 保持不变；200 一次性凭据 |
| `runner create --name N [--platform P] [--labels JSON]` | `POST /api/v1/runners` | 不扩展既有创建字段 |
| `runner list [--limit N] [--cursor C]` / `runner get <id>` | `GET /api/v1/runners[/{id}]` | 分页/详情，永不返回凭据 |
| `runner update <id> [--name N] [--platform P] [--labels JSON] [--max-concurrency N] [--status ready\|draining\|disabled] [--version N]` | `PATCH /api/v1/runners/{id}` | 非空；labels 为字符串值 JSON 对象、整图替换；并发 1—64 |
| `runner rotate-credentials <id> [--version N]` | `POST .../{id}/credentials/rotate` | 旧 hash 立即失效；disabled 可轮换但不启用 |
| `runner attempts <id> [--limit N] [--cursor C]` | `GET .../{id}/attempts` | 仅 leased/running 且租约未过期，管理员只读分页，不续租/回收 |

Runner ready/draining/disabled 可任意显式切换；draining 接受已有 attempt 回报但不接新 claim，disabled 拒绝全部执行凭据使用。`--status`、`--max-concurrency`、labels JSON 与空更新在本地校验，错误退出 2；HTTP 409 `VERSION_CONFLICT` / `TOKEN_NOT_ROTATABLE` 退出 5。CLI 不提供 Runner 执行指令或 PR/评审。

### 3.2.2 发布、环境与部署（schema 15 整合）

发布只接受同仓库、`kind=build` 且 `state=succeeded` 的 Job；服务端逐制品重算 SHA-256 并保存不可变快照，重复 `version_label` 返回 409。环境与部署写操作要求人类 `project.manage`；有效 Agent/Runner 凭据返回 403（退出 6）。环境更新/删除与部署取消/回滚/对账复用隐式 ETag + `--version N`：省略版本时先 GET，显式版本用于 CAS，过期版本 409 → 退出 5。发布与只读命令不需要 `If-Match`。

| 命令 | HTTP | 约束 |
| --- | --- | --- |
| `release publish <repository-id> --job JOB --version-label LABEL` | `POST /api/v1/repositories/{id}/releases` | 正文仅 `build_job_id`/`version_label`；201 返回 `Release`，Location 不使用 |
| `release list <repository-id> [--limit N] [--cursor C]` | `GET .../{id}/releases` | `limit` 1—200；`ReleasePage`，末尾 `next_cursor` |
| `release get <release-id>` | `GET /api/v1/releases/{id}` | `Release` |
| `environment create <project-id> --slug S --name N [--description TEXT] [--target-platform P] [--target-labels JSON]` | `POST /api/v1/projects/{id}/environments` | 正文仅声明字段；labels 是字符串值 JSON 对象；201 返回 `Environment` |
| `environment list <project-id> [--limit N] [--cursor C]` | `GET /api/v1/projects/{id}/environments` | `limit` 1—200；`EnvironmentPage` |
| `environment get <id>` | `GET /api/v1/environments/{id}` | `Environment` |
| `environment update <id> [--name N] [--description TEXT] [--target-platform P] [--target-labels JSON] [--state active\|blocked] [--version N]` | `PATCH /api/v1/environments/{id}` | 非空；`unknown` 不可由客户端设置 |
| `environment delete <id> [--version N]` | `DELETE /api/v1/environments/{id}` | 204；活动部署时 409 `ENVIRONMENT_STATE_CONFLICT` |
| `deployment create <environment-id> --release RELEASE` | `POST /api/v1/environments/{id}/deployments` | 正文仅 `release_id`；201 返回 `Deployment`，环境须 active 且同工程、无其它活动部署 |
| `deployment get <id>` | `GET /api/v1/deployments/{id}` | `Deployment`（含 events） |
| `deployment list <environment-id> [--limit N] [--cursor C]` | `GET .../environments/{id}/deployments` | `limit` 1—200；`DeploymentPage` |
| `deployment cancel <id> [--version N]` | `POST /api/v1/deployments/{id}/cancel` | 无正文；queued 变 canceled，运行中仅请求取消 |
| `deployment rollback <id> [--version N]` | `POST /api/v1/deployments/{id}/rollback` | 无正文；仅 succeeded，201 返回新的 queued `Deployment` |
| `deployment reconcile <id> --observed succeeded\|failed\|rolled_back [--release RELEASE] [--version N]` | `POST /api/v1/deployments/{id}/reconcile` | 正文 `observed` + 可选 `release_id`；仅 unknown 可对账；`failed` 不接受 `--release`（本地退出 2） |

Job 创建/执行与 Runner claim/attempt 仍不在 CLI 范围：构建 Job 由既有 HTTP 接口创建，`hub-runner` 负责执行；CLI 从已成功 Job 发布 release，并排队与观察部署。

### 3.3 浏览查询

| 命令 | HTTP | 说明 / 选项 |
| --- | --- | --- |
| `project list [--limit N] [--cursor C]` | `GET /api/v1/projects` | |
| `project create --slug S --name N [--description D]` | `POST /api/v1/projects` | |
| `project get <id>` | `GET /api/v1/projects/{id}` | |
| `project update <id> [--name N] [--description D] [--version N]` | `PATCH /api/v1/projects/{id}` | |
| `project capabilities <id>` | `GET /api/v1/projects/{id}/capabilities` | 每行一个 action |
| `repo list --project P [--limit N] [--cursor C]` | `GET /api/v1/projects/{id}/repositories` | |
| `repo create --project P --slug S --name N [--description D] [--default-branch B]` | `POST /api/v1/projects/{id}/repositories` | |
| `repo get <id>` / `repo update ...` / `repo archive <id>` / `repo restore <id>` / `repo delete <id>` | `/api/v1/repositories/{id}[...]` | 写操作按 §2 隐式取 `ETag`；`repo update` 可改 slug/name/description/default-branch |
| `repo refs <id>` | `GET .../refs` | 表格：`TYPE NAME OID` |
| `repo commits <id> [--ref R] [--limit N] [--offset N]` | `GET .../commits` | 表格：短 OID、作者、提交时间、subject |
| `repo commit <id> <oid>` | `GET .../commits/{oid}` | 头信息 + 统计 + 逐文件增删行 |
| `repo tree <id> [--ref R] [--path P]` | `GET .../tree` | 表格：类型、大小、模式、名称；`truncated` 时告警 |
| `repo blob <id> <oid> [--output FILE]` | `GET .../blobs/{oid}` | 默认把 base64 解码后写 stdout；`--output` 写文件；`--json` 输出原始信封 |
| `repo diff <id> --base B --head H [--patch]` | `GET .../diff` | 默认打印统计与文件表；`--patch` 追加统一 diff 文本 |

### 3.4 代码操作

| 命令 | 实现 |
| --- | --- |
| `git clone <repo-id> [--dir DIR]` | `repo get` 取 `clone_url` → `git clone <带凭据URL> <DIR>`（`DIR` 默认取仓库 slug）→ `git -C <DIR> remote set-url origin <无凭据绝对URL>` |
| `git fetch <repo-id> [--dir DIR]` | `git -C <DIR> fetch <带凭据URL> +refs/heads/*:refs/remotes/hub/*`（`--dir` 默认 `.`） |
| `git push <repo-id> [--dir DIR] [--branch B]` | `git -C <DIR> push <带凭据URL> HEAD`（`B` 给出时用 `<B>:refs/heads/<B>`） |

子进程环境设置 `GIT_TERMINAL_PROMPT=0`，避免在非交互环境挂起。带凭据 URL 只在本进程 argv 中出现，不写日志、不写 `.git/config`。

### 3.5 输出与退出码

- 列表类：ASCII 表，列间两空格，首行列名；末尾一行 `next_cursor: <值>` 或 `next_offset: <值>`（无更多时打印 `-`）。
- 对象类：`key: value`，按键名字典序；数组用 `[a, b]`；`null` 打印 `-`。
- `repo get/create` 额外打印 `clone_url_absolute: <server + clone_url>`（仅人类可读模式）。
- `--json`：原样输出响应正文；`204` 无输出；`health --json` 例外，输出 CLI 合成的 `{"live":{...},"ready":{...}}`。
- 错误统一写 stderr：`hub-cli: <CODE>: <message> (request_id=<id>)`；网络/解析错误为 `hub-cli: NETWORK: ...`。

| 退出码 | 含义 |
| --- | --- |
| 0 | 成功 |
| 1 | 网络失败、服务端 5xx、响应不可解析、`health` 不就绪、git 失败（可用 git 自身退出码） |
| 2 | 本地用法错误（未知命令/选项、缺参数、布尔或数字非法、stdin 密码为空） |
| 3 | HTTP 401（未认证或会话过期） |
| 4 | HTTP 404（不存在或无权，服务端不区分） |
| 5 | HTTP 409 / 412 / 428（冲突、版本过期、缺少前置条件） |
| 6 | 其它 4xx（400/403/413/415/422） |

### 3.6 令牌预检

请求前若配置中的 `token_expires_at` 已过期，直接报 `SESSION_EXPIRED`、退出 3，不发请求。服务端返回 401 时同样退出 3，并提示 `hub-cli auth login`。

## 4. 配置与凭据

配置文件定位顺序：

1. `--config PATH`
2. `HUB_CONFIG`
3. `$XDG_CONFIG_HOME/hub/config.json`
4. `$HOME/.config/hub/config.json`
5. Windows：`%APPDATA%\hub\config.json`（无 `APPDATA` 时退回上一条）

内容：

```json
{
  "server_url": "http://127.0.0.1:8080",
  "username": "admin",
  "access_token": "<opaque>",
  "token_expires_at": "2026-12-04T11:22:33.000Z"
}
```

- 写入使用同目录临时文件 + 原子改名；POSIX 下以 `0600` 创建（目录 `0700`），Windows 不做 ACL 处理，仅在文档提示。
- 文件缺失不算错误：没有 `--token`/`HUB_TOKEN` 时按未认证处理，请求会得到 401 并提示登录。
- `auth logout` 只清除 `access_token`/`token_expires_at`/`username`，保留 `server_url`。
- 本片不存密码，不做多服务器 profile。

## 5. 实现清单（仅改这些文件）

### 5.1 `apps/cli_main.cpp`（新增）

结构：

1. `Options`/`ArgList`：解析全局选项与子命令，未知项报用法错误。
2. `Url` 解析与拼装（scheme/host/port/base path），支持 `http` 与 `https`。
3. `HttpClient` 封装：一次调用创建一个 `drogon::HttpClient`，`sendRequest` 回调写入 `std::promise`，主线程 `wait_for(timeout)`；返回 `status/body/headers`。
4. `Config` 读写（路径解析、`0600` 创建、原子写）。
5. JSON 辅助（取值、类型判别、错误封套解析）与渲染器（表格、`key: value`、时间原样输出）。
6. `Api` 帮助函数：带令牌发请求、按状态码抛 `CliError{exit_code, code, message, request_id}`。
7. 各命令处理函数与 `Run<组>(...)` 分发。
8. `main`：`--version`/`help` 短路 → 分发 → 捕获 `CliError` 映射退出码。

要点：

- 不做 `--data-dir` 之类本地路径选项；出现即未知选项（退出 2），从接口上就杜绝绕过 API。
- base64 解码只为实现 `repo blob`，在 `cli_main.cpp` 内部完成（不新增 `hub_core` 依赖）。
- 密码读取：`std::getline(std::cin, line)`，去掉行尾 `\r`；空行报用法错误。
- `Grant`/`Team` 等需要版本的场景，用一次额外的 `GET`（或列出工程授权）取版本，失败即按对应退出码返回。

### 5.2 `CMakeLists.txt`

```cmake
if(HUB_BUILD_SERVER)
    add_executable(hub-cli apps/cli_main.cpp)
    target_link_libraries(hub-cli PRIVATE Drogon::Drogon)
endif()
```

- `install(TARGETS hub-cli ...)` 与 `hub-server` 同条件。
- `Python3` 存在时注册 CTest `hub-cli`（`tests/cli_e2e.py`），与 `hub-http` 同样的 `TMPDIR` 环境。
- 若 `Drogon::Drogon` 未导出 jsoncpp，显式 `find_package(Jsoncpp)` 并链接（实施时以构建结果为准）。

### 5.3 `tests/cli_e2e.py`（新增）

复用 `http_e2e.py` 的进程编排（`hub-admin init` → 选空闲端口 → 启动 `hub-server` → 等待 `/health/ready`），对 `hub-cli` 做黑盒调用。

辅助函数：`run_cli(*args, input=None, env=None)` 返回 `(code, stdout, stderr)`；`cli_json(*args)` 解析 `--json` 输出；`push_file(repo_id, ...)` 用真实 git 推送内容。

## 6. 测试计划

`tests/cli_e2e.py`（单一 `unittest` 类，至少 9 个用例）：

1. **帮助与用法**：`--help` 列组、`--version`、未知组/未知选项/缺必需参数 → 退出 2；`--data-dir` → 退出 2（证明没有本地直连入口）。
2. **登录与配置**：`auth login` 写配置（POSIX 权限 `0600`，读取 `access_token`）；`auth whoami` 免 `--token` 可用；错误密码 → 3；`auth logout` 后 `whoami` → 3 且配置内令牌被清除。
3. **健康检查**：`health` 退出 0 且输出包含 `live`/`ready`/`git`；`--json` 输出可解析。
4. **工程与仓库生命周期**：`project create/list/get/update`（两次连续 update 都成功 ⇒ 隐式 `ETag`）、`repo create/list/get/update/archive/restore/delete`；删除后 `repo get` → 4；`--json` 输出按 OpenAPI `Project`/`Repository` schema 校验。
5. **账号、团队、授权**：`user create/list/update/reset-password/revoke-sessions/delete`（新密码可登录、旧令牌失效）；`team` 增删成员与 `--version` 冲突 → 5；`grant add/list/remove`，撤销后该用户工程可见性变化。
6. **浏览历史**：真实 push 两个提交 → `repo refs/commits/commit/tree/blob/diff`；`repo blob --output` 文件内容与源文件一致；`--json` 输出分别按 `GitRefList`/`CommitPage`/`CommitDetail`/`TreeListing`/`BlobContent`/`DiffResult` 校验；空仓库 `refs` 为空数组。
7. **错误退出码**：错误令牌 → 3；不存在工程 → 4；过期 `--version` → 5；非法 UUID 的服务端 400 → 6；`repo commits --limit 0` → 2（本地校验）。
8. **代码操作**：`git clone <repo-id> --dir` 克隆空仓库 → 提交并 `git push <repo-id>` → `repo refs` 出现分支 → 第二个目录 `git clone` 看到文件；`git fetch` 在落后目录拿到新提交（`refs/remotes/hub/*`）。
9. **凭据隔离**：`git clone` 后 `.git/config` 的 `origin` 不含令牌；配置文件不写密码字段。
10. **环境生命周期**：`environment create/list/get/update/delete`；`--json` 按 `Environment`/`EnvironmentPage` 校验；隐式 ETag 更新、过期 `--version` → 5；删除后 → 4；platform/labels/state 本地校验 → 2。
11. **发布**：queued/未知 Job 拒绝（5/4）；真实 `hub-runner` 构建成功后 `release publish`，`Release`/`ReleasePage` schema；重复标签 → 5；`release get/list` 文本与分页输出。
12. **部署**：`deployment create/get/list` 的 `Deployment`/`DeploymentPage` schema；queued 部署可 `cancel`；queued 状态对账被服务端拒绝（5）、非法 `--observed` 与 `--observed failed --release` 本地拒绝（2）；取消/回滚状态冲突 → 5。

## 7. 明确不做

- 不做交互式 REPL、不做 shell 补全、不打包安装脚本。
- 不做自动翻页、不做 `--watch`、不做输出重定向到文件（除 `repo blob --output`）。
- 不实现 `CommitChanges`、分支/标签写操作（对应 API 尚不存在）。
- 不做 PAT/多账号 profile、不做 OAuth/SSO、不做代理设置。
- 不实现 Job 创建/执行、Runner claim/attempt/reconcile 之外的部署状态机操作；CLI 只调用既有的发布/环境/部署 HTTP 接口。
- 不新增 HTTP 端点，不改数据库 schema，不改 `hub-admin` 行为。
- 不创建 git 提交。

## 8. 验收

1. `ctest --preset linux-debug` 下 `hub-core`、`hub-http`、`hub-cli` 全绿；Release 与 ASAN 核心测试维持通过（2026-12-04 实测：Debug 138 s / Release 154 s / ASAN 33 s，全部通过）。
2. CLI 覆盖 §3 全部命令，且每条命令的路径与 `api/openapi.json` 一致（`--json` 输出过 schema 校验）。
3. 无任何直连数据库/数据目录的代码路径：目标不链接 `hub_core`，无本地路径选项（`cli_e2e` 断言 `--data-dir` 被当成未知选项）。
4. 文档同步：`docs/wiki/14-CLI命令行.md`、`docs/wiki/01`、`03`、`10`、`11`、`13`、`README.md`、`HANDOFF.md`。
