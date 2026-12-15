# 14 CLI 命令行客户端

- 类型：Reference + How-to
- 读者：日常使用者、脚本/Agent 接入方、维护 CLI 的开发者
- 真相源：`apps/cli_main.cpp`、`apps/cli/cli_runtime.{hpp,cpp}`、`apps/cli/commands/{auth,identity,project,repository,git,agent}.cpp`、`apps/cli/cli_config.cpp`、`apps/cli/cli_output.cpp`、`apps/cli/cli_payload.cpp`、`apps/cli/git_process.cpp`、`tests/cli_e2e.py`、`docs/specs/cli/spec.md`、`api/openapi.json`
- 最后核对：2026-12-07（`hub-cli` 0.1.0；服务账号/Runner 生命周期、发布/环境/部署命令与测试已补充，本切片测试结果以实际运行报告为准）

## 1. 一句话理解

`hub-cli` 是 Hub 的**在线**客户端：所有读写都走 `api/openapi.json` 声明的 HTTP 接口，clone/fetch/push 则调用官方 `git`。它**不链接 `hub_core`**，因此编译期就不具备打开 SQLite 或读写 `<data>/` 的能力；离线运维（初始化、解冻、回收站清理）仍由 `hub-admin` 负责。

## 2. 全局选项与凭据

```sh
hub-cli [global options] <group> <command> [options]
```

| 选项 | 环境变量 | 说明 |
|---|---|---|
| `--server URL` | `HUB_URL` | 服务地址；缺协议时补 `http://` |
| `--token TOKEN` | `HUB_TOKEN` | 会话令牌 |
| `--config PATH` | `HUB_CONFIG` | 配置文件路径 |
| `--json` | — | 原样输出服务端 JSON |
| `--timeout SECONDS` | — | HTTP 超时，1—300，默认 30 |
| `-h`, `--help` | — | 帮助；`hub-cli help <group>` 等价 |
| `version`（子命令） | — | 打印 `hub-cli 0.1.0` |

优先级：命令行 > 环境变量 > 配置文件。配置文件定位顺序为 `--config` → `HUB_CONFIG` → `$XDG_CONFIG_HOME/hub/config.json` → `$HOME/.config/hub/config.json` → Windows `%APPDATA%\hub\config.json`。

配置内容只有四项：`server_url`、`username`、`access_token`、`token_expires_at`。**不存密码**。POSIX 下以 `0600` 创建并原子替换；Windows 不做 ACL 加固，共享机器上应改用 `HUB_TOKEN`。

请求前若 `token_expires_at` 已过期，直接报 `SESSION_EXPIRED`（退出 3），不发请求；服务端返回 401 时同样退出 3。

## 3. 命令表

### 3.1 认证与健康

| 命令 | 说明 |
|---|---|
| `auth login --username U --password-stdin` | 密码读 stdin；成功写配置并打印用户名与过期时间 |
| `auth logout` | 尽力吊销会话，再清除本地令牌（吊销失败只告警） |
| `auth whoami` | `GET /api/v1/me` |
| `health` | 依次打 `/health/live`、`/health/ready`；未就绪退出 1 |

### 3.2 管理运维（需管理员）

| 命令 | 说明 |
|---|---|
| `user list [--limit N] [--cursor C]` | 分页列出账号（含软删除） |
| `user create --username U --password-stdin` | 创建非管理员 |
| `user get <id>` | 详情 |
| `user update <id> [--username N] [--admin true\|false] [--active true\|false] [--version N]` | 至少给一个字段 |
| `user delete <id> [--version N]` | 软删除 |
| `user reset-password <id> --password-stdin [--version N]` | 重置密码并吊销全部会话 |
| `user revoke-sessions <id> [--version N]` | 吊销会话 |
| `team list/create/get/update/delete` | 团队 CRUD |
| `team members list <team>` | 成员分页，末尾打印 `team_version` |
| `team members add\|remove <team> <user> [--version N]` | 成员增删 |
| `grant list --project P` | 工程授权分页 |
| `grant add --project P (--user U \| --team T \| --service-account ID) --role R` | `R` ∈ owner/maintainer/developer/reporter/viewer；service account 不允许 owner |
| `grant remove --project P <grant-id> [--version N]` | 版本默认通过列授权反查 |
| `service-account create --name N [--description TEXT]` | 创建无密码 service account |
| `service-account list [--limit N] [--cursor C]` / `service-account get <id>` | 分页（含 version）/ 详情 |
| `service-account update <id> [--name N] [--description TEXT] [--active true\|false] [--version N]` | 非空 PATCH；停用永久撤销全部 token，重新启用不复活 |
| `service-account revoke-tokens <id> [--version N]` | 无正文，按账号版本全撤销并推进版本，输出更新账号 |
| `service-account token create <account> --name N --scopes S [--projects IDS] [--repos IDS] [--days N]` | `S` 为逗号分隔的仓库/Job/附件 scopes；默认 7 天；平铺凭据只在本次输出 |
| `service-account token list <account> [--limit N] [--cursor C]` | token 元数据分页，不返回明文 |
| `service-account token revoke <account> <token>` | 单 token 立即撤销，保留原接口 |
| `service-account token rotate <account> <token> [--version N]` | 无正文，版本取账号；新 token ID/旧 token 撤销，复制 name/scopes/资源/原 expires_at，不延长有效期 |
| `runner create --name N [--platform P] [--labels JSON]` | 仅保留既有创建字段；一次性平铺凭据输出 |
| `runner list [--limit N] [--cursor C]` / `runner get <id>` | Runner 分页 / 详情（不含凭据） |
| `runner update <id> [--name N] [--platform P] [--labels JSON] [--max-concurrency N] [--status ready\|draining\|disabled] [--version N]` | 非空 PATCH；labels 整图替换；max-concurrency 1—64；任意显式状态切换 |
| `runner rotate-credentials <id> [--version N]` | 无正文；旧凭据立即失效；disabled 也可轮换但不启用 |
| `runner attempts <id> [--limit N] [--cursor C]` | 人类管理员只读分页；仅 leased/running 且租约未过期，不续租或回收 |

### 3.2.2 发布 / 环境 / 部署（schema 15）

发布只接受同仓库、同为 `build` 且已 `succeeded` 的 Job；服务端会逐制品重算 SHA-256 并保存不可变快照，重复 `version_label` 返回 409。环境与部署的写操作要求人类 `project.manage` Grant（有效 Agent/Runner 凭据为 403）。环境更新/删除、部署取消/回滚/对账沿用隐式 ETag + `--version N` 显式 CAS；发布与只读命令不需要 `If-Match`。

| 命令 | 说明 |
|---|---|
| `release publish <repository-id> --job JOB --version-label LABEL` | 发布 succeeded build Job 的制品快照；成功输出 `Release` |
| `release list <repository-id> [--limit N] [--cursor C]` | 表格 `ID VERSION_LABEL STATE COMMIT_OID BUILD_JOB_ID CREATED_AT`；末尾 `next_cursor` |
| `release get <release-id>` | 发布详情（含 artifacts 与 manifest） |
| `environment create <project-id> --slug S --name N [--description TEXT] [--target-platform P] [--target-labels JSON]` | 创建环境；platform/labels 使用 Runner 路由语法，JSON 须为字符串值对象 |
| `environment list <project-id> [--limit N] [--cursor C]` | 表格 `ID SLUG NAME STATE CURRENT_RELEASE_ID TARGET_PLATFORM VERSION` |
| `environment get <id>` | 环境详情 |
| `environment update <id> [--name N] [--description TEXT] [--target-platform P] [--target-labels JSON] [--state active\|blocked] [--version N]` | 非空 PATCH；`unknown` 为系统状态，不能在此设置 |
| `environment delete <id> [--version N]` | 存在活动部署时服务端返回 409；成功打印删除 id |
| `deployment create <environment-id> --release RELEASE` | 排队部署；环境须 active、发布须 published 且同工程、不得已有活动部署 |
| `deployment get <id>` | 部署详情（含事件） |
| `deployment list <environment-id> [--limit N] [--cursor C]` | 表格 `ID ENVIRONMENT_ID RELEASE_ID ACTION STATE JOB_ID VERSION CREATED_AT` |
| `deployment cancel <id> [--version N]` | queued 直接取消；claimed/running 仅请求取消（状态可能不变） |
| `deployment rollback <id> [--version N]` | 仅 succeeded 部署可回滚；创建新的 queued rollback 部署，成功后环境才切回上一发布 |
| `deployment reconcile <id> --observed succeeded\|failed\|rolled_back [--release RELEASE] [--version N]` | 仅 unknown 部署可对账；`failed` 不接受 `--release`（本地退出 2） |

发布页面与实体、环境页面与实体、部署页面与实体均可通过 `--json` 原样输出，并由 `tests/cli_e2e.py` 按 OpenAPI schema 校验。CLI 不提供 Job 创建/执行指令，构建 Job 与 `hub-runner` 执行仍由既有接口/进程完成。

### 3.3 浏览查询

| 命令 | 说明 |
|---|---|
| `project list/create/get/update` | 工程元数据 |
| `project capabilities <id>` | 每行一个 action |
| `repo list --project P` / `repo create --project P --slug S --name N` | 仓库列表/创建 |
| `repo get/update/archive/restore/delete <id>` | 仓库生命周期；`repo get` 额外打印 `clone_url_absolute` |
| `repo refs <repo>` | 表格 `TYPE NAME OID` |
| `repo refs create <repo> --name REF --oid OID` | 创建分支或标签；成功输出 `GitRef` |
| `repo refs delete <repo> --name REF --expected-oid OID` | 使用 CAS 删除分支或标签；成功输出删除名称 |
| `repo commits <repo> [--ref R] [--limit N] [--offset N]` | 短 OID、作者、提交时间、subject；末尾 `next_offset` |
| `repo commit <repo> <oid>` | 头信息、统计、逐文件增删行、完整 message |
| `repo tree <repo> [--ref R] [--path P]` | 类型/大小/模式/名称；`truncated` 为真时提示 |
| `repo blob <repo> <oid> [--output FILE]` | 默认解码 base64 写 stdout；`--output` 落文件；`--json` 输出原始信封 |
| `repo diff <repo> --base B --head H [--patch]` | 默认统计与文件表；`--patch` 追加统一 diff |
| `repo knowledge tree <repo> [--ref R]` | 知识页导航：`ref`/`resolved_oid` 与 `TYPE SIZE PATH` 表 |
| `repo knowledge page <repo> --path P [--ref R\|--oid O]` | 头信息（title/path/source_oid/blob_oid）后打印 Markdown 原文 |
| `repo knowledge search <repo> --q TEXT [--limit N]` | `status`/`indexed_oid` 与 `PATH TITLE SCORE` 表 |
| `repo knowledge status <repo>` | 索引状态、`page_count`、`indexed_at` 与 `last_error` |
| `attachment upload <repo> --file PATH [--name N] [--content-type T]` | multipart 上传，打印附件元数据；默认显示名取文件名 |
| `attachment get <attachment>` | 附件元数据（含 `download_url`、`sha256`、版本） |
| `attachment download <attachment> [--output FILE]` | 下载原始字节；`--output` 落文件并打印大小 |
| `attachment delete <attachment> [--version N]` | 软件删除；省略 `--version` 时先读 ETag |

### 3.4 代码操作

| 命令 | 行为 |
|---|---|
| `git clone <repo> [--dir DIR]` | 取 `clone_url` → `git clone <带凭据URL> <DIR>`（默认目录为仓库 slug）→ 把 `origin` 改回无凭据地址 |
| `git fetch <repo> [--dir DIR]` | `git -C DIR fetch <带凭据URL> +refs/heads/*:refs/remotes/hub/*` |
| `git push <repo> [--dir DIR] [--branch B]` | 默认 `push <URL> HEAD`；`--branch B` 时 `push <URL> B:refs/heads/B` |

Agent token 可通过普通 `--token`/`HUB_TOKEN` 按当前 scopes/Grant/资源范围使用只读与受限写命令；只允许显式仓库的 `refs/heads/agent/*` 写入，不能写默认分支/tag/force push。生命周期管理仅允许人类管理员，有效 Agent/Runner 凭据返回 403（退出码 6）；撤销/过期/disabled Runner 凭据返回 401（退出码 3）。CLI 不会把一次性 Agent/Runner token 写入配置文件；轮换输出应作为秘密妥善交付，不要写入日志。

带凭据 URL 只在子进程 argv 中出现，不写日志、不写 `.git/config`（clone 后会覆盖 `origin`）。所有 git 子进程设置 `GIT_TERMINAL_PROMPT=0`，非交互环境不会挂起；git 的进度与报错直接透传到终端。

## 4. 输出与退出码

- 列表：ASCII 表，两空格分隔，UTF-8 宽度对齐（中文名不会错位），末尾打印 `next_cursor:` / `next_offset:`（无更多为 `-`）。
- 对象：`key: value`，按键名排序；`null` 打印 `-`，数组打印 `[a, b]`。
- 错误写 stderr：`hub-cli: <CODE>: <message> (request_id=<id>)`。

| 退出码 | 含义 |
|---|---|
| 0 | 成功 |
| 1 | 网络失败、5xx、响应不可解析、`health` 未就绪、git 失败（可用 git 自身退出码） |
| 2 | 本地用法错误（未知选项/命令、缺参数、数字或布尔非法、stdin 密码为空） |
| 3 | 401（未认证/会话过期/令牌被撤销） |
| 4 | 404（不存在或无权，服务端不区分） |
| 5 | 409 / 412 / 428（版本冲突、缺少 `If-Match`） |
| 6 | 其它 4xx（400/403/413/415/422） |

## 5. 行为细节

1. **隐式版本读取**：所有需要 `If-Match` 的写操作（含服务账号/Runner 更新、全 token 撤销、token/Runner 凭据轮换、环境更新/删除、部署取消/回滚/对账）先 `GET` 实体取 `ETag`，再发写请求；`--version N` 跳过读取，用于显式 CAS（拿旧版本会得到 409 → 退出 5）。token 轮换使用账号版本。轮换/全撤销、部署取消/回滚请求不发送 JSON 正文。
2. **分页不自动翻页**：只取一页并打印下一页游标，行为确定，脚本自行循环。
3. **密码只走 stdin**：`--password-stdin` 读取一行并去掉行尾 `\r`；空密码报用法错误。
4. **参数在本地先校验**：新增的发布/环境/部署列表 `--limit` 为 1—200（`repo commits` 沿用 1—100 的偏移分页）、`--offset` 为 0—1000000、平台/标签 JSON、枚举值（如 `--state`、`--observed`）等明显错误不会发请求；服务端仍会独立校验。
5. **`health --json`** 是唯一自行拼装的 JSON：`{"live": {...}, "ready": {...}}`，便于一次判断两项。

## 6. 已知边界

- 不提供交互式 REPL、shell 补全、自动翻页、多服务器 profile、PAT 或代理配置。
- 只接受 UUID；`hub-cli` 不做 slug → id 的名称解析（先用 `project list` / `repo list` 查 id）。
- 令牌进入 git 子进程 argv，同机其他用户可见（私网可接受，与既有 `git clone http://hub:<token>@...` 口径一致）。
- 未实现的写 API（受控合并、cherry-pick、PR/评审）没有对应命令；分支/标签独立创建与 CAS 删除已由 `repo refs create/delete` 提供。Job 创建/执行与 Runner claim 不在 CLI 范围内：CLI 只发布已成功的 build Job，并排队/查询/取消/回滚/对账部署。
- Windows 下 git 子进程、配置权限未实测；Linux/WSL 已由 CTest 覆盖。

## 7. 测试

`tests/cli_e2e.py`（CTest 名 `hub-cli`）启动真实 `hub-admin`/`hub-server`，用真实 `git` 推送；已有场景保留，并增加生命周期用例（新增用例是否通过以运行报告为准）：

1. 帮助、版本、未知组/选项、缺参数（均退出 2）；
2. 登录/登出/`whoami`、配置 `0600`（文件系统支持时）、错误密码退出 3；
3. 健康检查与不可达地址退出 1；
4. 工程与仓库全生命周期、连续两次隐式 `ETag` 更新、过期 `--version` 退出 5、删除后 404；
5. 账号、团队、授权：重置密码后可登录、吊销后旧令牌 401、成员版本冲突、授权增删；
6. 真实推送后的 refs/commits/commit/tree/blob/diff，`repo refs create/delete` 的 JSON schema、CAS 冲突和删除闭环，blob 落盘逐字节比对，`--patch` 输出；
7. 错误退出码矩阵（3/4/6/2）；
8. clone/push/fetch 闭环，`origin` 不含令牌；
9. 凭据优先级：配置文件 → `HUB_TOKEN` → `--token`/`HUB_URL` 覆盖；
10. 知识库：`repo knowledge tree/page/search/status` 的 JSON schema 与文本输出、空仓库 `empty`、缺 `--q`/`--path` 退出 2；
11. 附件：`attachment upload/get/download/delete` 的 JSON schema、下载逐字节一致、缺 `--file`/未知选项退出 2、删除后 404 退出 4；
12. 原有 Agent token 签发、资源读取、元数据与单 token 撤销；
13. 服务账号隐式 ETag 更新/显式版本冲突、轮换复制原 scopes/资源/到期时间、旧 token 失效、全撤销推进版本、停用后重新启用不复活凭据；
14. Runner 注册/分页/详情、更新全部生命周期字段、版本冲突、凭据轮换与旧凭据失效、disabled 轮换不启用、活动列表只读空页与文本输出、本地参数校验；
15. 环境创建/列表/详情/更新/删除、`Environment`/`EnvironmentPage` schema、隐式 ETag 与 `--version` 冲突退出 5、删除后 404、非法 platform/labels/state 退出 2；
16. 真实 `hub-runner` 构建后发布：queued Job 发布退出 5、未知 Job 退出 4、成功发布 `Release` schema、重复标签退出 5、`release list/get` 与 schema、缺参数退出 2；
17. 部署 create/get/list 与 `Deployment`/`DeploymentPage` schema、queued 取消、对账本地枚举校验退出 2 与非 unknown 状态服务端冲突退出 5、取消/回滚状态冲突、部署参数错误退出 2。
