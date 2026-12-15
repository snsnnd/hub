# 13 Git 仓库托管

- 类型：Explanation + Reference
- 读者：后端开发、运维、需要接入 Git 的客户端开发者
- 真相源：`src/repository/store.{hpp,cpp}`、`src/repository/git.{hpp,cpp}`、`src/repository/git_{lifecycle,recovery,http,history,refs,mutation}.cpp`、`src/repository/git_detail.hpp`、`src/app/application_{repository,git}.cpp`、`src/transport/server_repository.cpp`、`src/transport/server_git.cpp`、`apps/hook_main.cpp`、`api/openapi.json`
- 最后核对：2026-12-07（Hub 0.5.0，OpenAPI 0.8.0，schema 11；真实 Git CLI 端到端已通过）

## 1. 边界：我们托管，但不重写 Git

Git Smart HTTP 的 `Basic` password 接受人类会话令牌或 Agent token。人类和 Agent 都可按权限使用 fetch/clone；Agent 的写路径要求显式 repository 资源、`repository.write` scope 与 service-account Grant，只允许 `refs/heads/agent/*`，并由 hook 复核 token、Grant、scope、CAS/默认分支规则。Agent 不伪造人类 actor，Git operation 使用 `service_account:<id>`.

Hub **不实现** Git 对象格式、pack、ref 协商或 Smart HTTP 协议。仓库读写完全委托给本机官方 Git：

| 能力 | 实现者 |
|---|---|
| bare 仓库初始化、对象存储、pack、fetch/push 协议 | 官方 `git` 与 `git-http-backend` |
| 仓库元数据、权限、审计、生命周期恢复 | Hub（`repository::Store`、`repository::GitService`） |
| 推送准入与事后确认 | Hub 的 `hub-hook`（Git `pre-receive` / `post-receive`） |

`GitService::Serve` 只做三件事：以 CGI 环境调用 `git http-backend`、解析其输出为 HTTP 响应、在写路径上持有仓库级互斥并核对结果。这与 Gitea/GitLab 的“托管层 + 官方 Git”模式一致。

## 2. 数据布局

```text
<data>/
  repositories/
    <repository-uuid>.git/          # 发布后的 bare 仓库
      HEAD                          # 指向 default_branch
      config                        # http.receivepack=true
      hooks/pre-receive             # 固定 sh 脚本，exec "$HUB_HOOK_EXECUTABLE"
      hooks/post-receive
    .<repository-uuid>.creating-<uuid>/   # 仅创建期间存在，失败/崩溃后清理
  trash/
    <repository-uuid>.git/            # 已删除仓库的回收站，等待离线 purge
  db/hub.db                         # 仓库元数据与 Git 操作记录
```

- 磁盘路径只使用服务端 `repository.id`，从不使用客户端 `slug`，因此 slug 可重复规则变化不会影响存储路径。
- `state`：`provisioning`（创建中，API 不可见）→ `ready`；发生混合/不可判定的推送结果时进入 `reconciling`（冻结新写入）；`ready` 可被 Owner 归档为 `archived`（只读冻结写），恢复后回到 `ready`；删除是独立维度，用 `deleted_at` 标记并把目录移入 `trash/`。

## 3. 仓库创建（两阶段发布）

```mermaid
sequenceDiagram
    participant C as Client
    participant A as Application
    participant G as GitService
    participant FS as repositories/
    participant DB as SQLite
    C->>A: POST /api/v1/projects/{id}/repositories
    A->>A: 认证 + repository.create + 工程存在
    A->>G: Prepare(id, default_branch)
    G->>FS: git init --bare（staging 隐藏目录）+ 安装 hooks
    A->>DB: BEGIN；重新认证/授权；INSERT state=provisioning
    A->>G: Publish()
    G->>FS: 同卷 atomic rename → <id>.git
    A->>DB: state=ready（不推进 version）+ RepositoryCreated 事件
    A-->>C: 201 + ETag "v1" + clone_url
```

- 失败路径：数据库写失败删除 staging；发布后数据库写失败删除已发布目录；进程崩溃留下的 `provisioning` 行在下次启动时按磁盘是否存在而提升或删除。
- 内部 `provisioning → ready` 是尚未对外可见的转换，因此**不推进 version**；新仓库首次响应固定为 `"v1"`。
- `default_branch` 由 `git check-ref-format --branch` 校验，且拒绝以 `-` 开头。

## 4. HTTP 端点

### 4.1 REST

| 方法/路径 | 权限 | 说明 |
|---|---|---|
| `POST /api/v1/projects/{id}/repositories` | `repository.create`（管理员/Owner） | 创建并返回仓库 |
| `GET /api/v1/projects/{id}/repositories` | `repository.read` | UUID 游标分页，隐藏 `provisioning` 与已删除 |
| `GET /api/v1/repositories/{id}` | `repository.read` | 仓库详情 |
| `PATCH /api/v1/repositories/{id}` | `repository.write`（`default_branch` 另需 `repository.refs.manage`） | 改 name/slug/description/default_branch |
| `POST /api/v1/repositories/{id}/archive` | `project.manage` | 归档为只读 |
| `POST /api/v1/repositories/{id}/restore` | `project.manage` | 取消归档 |
| `DELETE /api/v1/repositories/{id}` | `project.manage` | 移入回收站并标记删除，返回 204 |
| `GET /api/v1/repositories/{id}/refs` | `repository.read` | 分支与标签 |
| `POST /api/v1/repositories/{id}/refs` | `repository.refs.manage` | 创建分支或标签，目标 OID 必须已存在 |
| `DELETE /api/v1/repositories/{id}/refs` | `repository.refs.manage` | 使用 `expected_oid` CAS 删除分支或标签；默认分支受保护 |
| `GET /api/v1/repositories/{id}/commits` | `repository.read` | 提交分页（`ref`/`limit`/`offset`） |
| `GET /api/v1/repositories/{id}/commits/{oid}` | `repository.read` | 提交详情与逐文件增删行 |
| `GET /api/v1/repositories/{id}/tree` | `repository.read` | 单层目录（`ref`/`path`） |
| `GET /api/v1/repositories/{id}/blobs/{oid}` | `repository.read` | base64 文件内容 |
| `GET /api/v1/repositories/{id}/diff` | `repository.read` | `base`/`head` 两点差异与 patch |

仓库 JSON 包含 `id/project_id/slug/name/description/default_branch/object_format/state/version/created_by/created_at/clone_url`。`clone_url` 是相对路径 `/git/<uuid>.git`。

### 4.3 生命周期语义

- 所有写操作要求 `If-Match: "vN"`（缺失 428、非法 400、落后 409 `VERSION_CONFLICT`），成功后 `version+1` 并追加事件。
- 改名：`name`/`slug`/`description` 在 `ready` 与 `archived` 下都可改；`slug` 仍受工程内唯一约束（冲突 409 `ALREADY_EXISTS`）；`reconciling` 下任何改名 409 `REPOSITORY_RECONCILING`。
- 默认分支：只允许在 `ready` 下修改，目标 `refs/heads/<branch>` 必须已存在（否则 409 `REF_NOT_FOUND`）；成功后同时执行 `git symbolic-ref HEAD`，保证 bare 仓库 `HEAD` 与元数据一致；归档状态下该字段 409 `REPOSITORY_ARCHIVED`。
- 归档：只接受 `ready→archived`，其它状态 409 `REPOSITORY_STATE_CONFLICT`。归档后 clone/fetch 正常，push 在传输层与 `pre-receive` 两层被拒，默认分支变更被拒；仓库仍出现在列表中。
- 删除：只接受 `ready`/`archived`，`reconciling` 或有未确认 Git 操作时 409 `REPOSITORY_RECONCILING`。实现为“移入回收站 + 软删除”：`repositories/<id>.git` rename 到 `trash/<id>.git`，数据库写 `deleted_at` 并推进版本，追加 `RepositoryDeleted`；此后详情、列表、Git 全部 404，slug 在清理前不可复用。DB 写失败会把目录移回。
- 物理清理只能离线执行 `hub-admin repository purge --data-dir <data> [--retention-days N]`（默认 30 天，占用实例锁）：删除超期行的 `deleted_at` 记录和对应 `trash/<id>.git`，输出 `Purged N repositories`。

### 4.5 分支与标签写 API

refs 写 API 不替代 Smart HTTP push，适合服务端或自动化流程创建、删除独立引用：

```text
POST   /api/v1/repositories/{id}/refs
DELETE /api/v1/repositories/{id}/refs
```

创建请求：

```json
{"name":"refs/heads/feature","oid":"<40位十六进制 commit OID>"}
```

删除请求：

```json
{"name":"refs/heads/feature","expected_oid":"<当前40位十六进制 OID>"}
```

- 只允许 `refs/heads/*` 与 `refs/tags/*`，名称还必须通过 Git `check-ref-format`。
- 创建分支要求目标对象是 commit；创建标签要求目标对象存在。已有 ref 创建返回 `409 ALREADY_EXISTS`。
- 删除使用 Git `update-ref` 的 expected OID CAS；不存在返回 `409 REF_NOT_FOUND`，OID 不匹配返回 `409 REF_CONFLICT`。
- `refs/heads/<default_branch>` 始终不能删除，返回 `409 DEFAULT_BRANCH_PROTECTED`。
- 两个端点都要求 `repository.refs.manage`，仓库必须是 `ready`；每次操作写入 `git_operations`，并由 `Reconcile()` 确认后才返回成功。

### 4.6 只读历史 API

六个端点全部只读：不写库、不写磁盘、不追加事件、不推进 `version`，不参与 `MutationMutex`，因此与 push 并发时只读到某一瞬间的 refs。实现不是集中在单个 `git.cpp` 中：`src/repository/git_history.cpp` 负责提交、tree、blob、diff 查询，`src/repository/git_refs.cpp` 负责 refs 与 OID 解析；`src/app/application_git.cpp` 负责认证、资源可见性、权限和委托；路由与响应分别位于 `src/transport/server_repository.cpp`、`src/transport/server.cpp` 和 `src/transport/server_json.cpp`。`src/repository/git.cpp` 只承载 GitService 的构造、可用性、互斥和通用进程辅助。

| 端点 | git 命令 | 说明 |
|---|---|---|
| `refs` | `for-each-ref --format=%(objectname) %(refname) refs/heads refs/tags` | annotated tag 的 oid 是 tag 对象本身 |
| `commits` | `log --skip=<offset> -n <limit+1> --format=%H%x00%P%x00...` | 一条提交一行，字段用 NUL 分隔；时间取 `%at`/`%ct` 秒 |
| `commits/{oid}` | `show -s` + `diff-tree --root -r -M -z --name-status/--numstat` | 根提交按空树展开；重命名状态为 `renamed` |
| `tree` | `rev-parse <commit>:<path>` + `cat-file -t` + `ls-tree -l -z` | 非目录或非 tree 一律 404；单层上限 1000 |
| `blobs/{oid}` | `cat-file -t` / `-s` / `blob` | 先判类型与大小（2 MiB），再读内容 |
| `diff` | `diff -M -z --name-status/--numstat/--patch <base> <head>` | 两点比较；patch 上限 5 MiB |

参数口径与错误码：

- `ref` 只接受 `refs/heads/*`、`refs/tags/*` 或 40 位十六进制 OID，省略时用 `refs/heads/<default_branch>`；前缀不符或 `git check-ref-format` 失败 400，显式给出但不存在的 ref 409 `REF_NOT_FOUND`。
- `path` 是仓库相对 POSIX 路径，拒绝绝对路径、空段、`.`、`..`、反斜杠与控制字符（400）。
- 空仓库：`refs` 空数组、`commits` 空页；`tree`/`blobs` 404。
- `diff --numstat -z` 有两种编码：普通条目把路径放在同一 token（`1\t0\tpath\0`），重命名条目把路径拆成后续两个 token；解析器按 `--name-status -z` 的状态判断分支，长度不一致时 503 `GIT_STORAGE_ERROR`。
- 所有输出经 UTF-8 清洗，非法字节替换为 `?`，避免 JSON 出现无效序列。

### 4.2 Smart HTTP

| 方法/路径 | 语义 |
|---|---|
| `GET /git/{id}.git/info/refs?service=git-upload-pack` | fetch/clone 的 ref 广告 |
| `POST /git/{id}.git/git-upload-pack` | fetch/clone 协商与 pack |
| `GET /git/{id}.git/info/refs?service=git-receive-pack` | push 的 ref 广告（需写权限） |
| `POST /git/{id}.git/git-receive-pack` | push（需写权限） |

```sh
git clone http://<username>:<access_token>@127.0.0.1:8080/git/<repository-uuid>.git
```

- 认证使用 HTTP Basic；**username 被忽略**，password 必须是一个有效的 Hub 会话令牌（当前与 REST 共用 8 小时会话）。
- 缺少/无效凭据返回 `401` 与 `WWW-Authenticate: Basic realm="hub"`。
- 授权在进入 `git-http-backend` 之前完成；push 还会在 `pre-receive` 中按当前数据库状态重新检查一次。
- 请求体上限 128 MiB，使用独立的 2 线程/16 队列 Git 工作池；普通 JSON 工作池为 4 线程/128 队列。设置 `GIT_TERMINAL_PROMPT=0` 可避免脚本在凭据失败时挂起。

`hub-cli` 把这套流程包成三个命令（详见 [14-CLI 命令行](14-CLI命令行.md)）：`hub-cli git clone <repo-id> --dir DIR` 用一次性带凭据 URL 克隆后把 `origin` 改回无凭据地址；`git fetch` 把分支取到 `refs/remotes/hub/*`；`git push` 默认 `push <URL> HEAD`，`--branch B` 时推 `B:refs/heads/B`。令牌只出现在子进程 argv，不写 `.git/config`。

## 5. 权限模型

角色到 repository action（`identity::Store::Capabilities`）：

| 角色 | repository.read | write | create | refs.manage |
|---|---|---|---|---|
| Owner | ✅ | ✅ | ✅ | ✅ |
| Maintainer | ✅ | ✅ | — | ✅ |
| Developer | ✅ | ✅ | — | — |
| Reporter / Viewer | ✅ | — | — | — |
| 管理员 | ✅ | ✅ | ✅ | ✅ |

`refs.manage` 控制非 `refs/heads/` 引用（例如 tag）。没有 `refs.manage` 的写者只能更新 `refs/heads/*`。

`pre-receive` 的检查顺序：

1. 环境变量完整，stdin 每行 `<old> <new> <ref>` 合法（40/64 hex、`refs/` 前缀、无控制字符、总量与条数上限）。
2. 令牌摘要仍对应 `active=1 AND deleted=0` 且未过期的会话，且用户 ID 与 HTTP 认证一致。
3. 仓库存在、属于同一工程、`state=ready`。
4. 当前工程能力仍包含 `repository.write`（权限撤销立即生效，即使 HTTP 认证发生在撤销之前）。
5. 默认分支（`refs/heads/<default_branch>`）禁止删除；已存在时必须是 fast-forward（`git merge-base --is-ancestor`）。
6. 非 `refs.manage` 用户只允许 `refs/heads/*`。
7. 在同一事务内写入 `git_operations(state=prepared)` 与该次推送的 ref 列表。

## 6. 推送一致性：prepared / confirmed / uncertain

| 阶段 | 写入 |
|---|---|
| 服务器接收 push | 生成 `operation_id`，注入 `HUB_OPERATION_ID` 等环境变量 |
| `pre-receive` 通过 | `git_operations` 行 `prepared` + `git_operation_refs` |
| refs 实际更新后 | `post-receive` 设为 `confirmed` 并追加 `RepositoryRefsChanged` 事件 |
| 进程退出后服务器复核 | `GitService::Reconcile`：全部 ref 等于 `new_oid` → `confirmed`；全部等于 `old_oid` → `rejected`；混合或不可判定 → `uncertain` + 仓库 `reconciling` |
| 启动恢复 | 对所有 `prepared`/`uncertain` 操作重新复核；`reconciling` 仓库仍可读，但拒绝新 push |

- 每次写请求持有该仓库的进程内 `std::mutex`，同一仓库的 push 串行化；fetch 不加锁。
- `post-receive` 失败不会让 Git 回滚已经写入的 refs；服务器在 `git http-backend` 返回后统一复核，避免“数据库说没成、磁盘说成了”。
- 复核为 `confirmed` 且有 ref 实际变化时，`Serve` 置 `GitHttpResponse::refs_changed`；`Application::ServeGit` 据此在**默认分支**变化后同步重建知识库索引（见 [15-知识库索引与检索](15-知识库索引与检索.md)）。索引失败只记录 `last_error`，不影响 push 结果。
- `git-http-backend` 成功但输出为空、超时（push 5 分钟 / fetch 2 分钟）或输出超过 256 MiB 时，写路径先复核再返回错误。
- 当前是单节点模型：实例锁保证同一数据目录只有一个 server，因此仓库互斥不需要跨进程锁；若未来多实例，必须先替换该设计。

### 6.1 解冻：`hub-admin repository reconcile`

`reconciling` 不是终态。`uncertain` 的推送在磁盘上可能是“部分 ref 落地”，服务器永远无法自行判定该保留哪一侧，因此解冻是一个**显式人工决策**，由离线管理命令执行：

```sh
hub-admin repository reconcile --data-dir <data> --repository <uuid>              # 只复核并报告
hub-admin repository reconcile --data-dir <data> --repository <uuid> --accept-current
```

- 该命令通过 `Application` 构造，因而会先取得数据目录实例锁：**服务在运行时直接拒绝执行**（`INSTANCE_IN_USE`），不存在与在途 push 抢 ref 的竞态。
- 默认行为只重新执行一次 `GitService::Evaluate`：全部等于 `new_oid` → `confirmed`，全部等于 `old_oid` → `rejected`，两者都不满足 → 仍 `uncertain` 且仓库保持 `reconciling`，退出码 `3`。
- `--accept-current` 用于“新旧都不匹配”的混合结果：以磁盘 refs 为真相（ref 不存在则记为全零 OID，即删除），写回该操作的 `new_oid`、置 `confirmed`、追加 `RepositoryRefsChanged` 事件并把仓库恢复 `ready`。Git 的 refs 本就是真相源，数据库是镜像，这一步是让镜像追上事实，而不是改写历史。
- 全部待复核操作结束后，若仓库仍为 `reconciling` 且已无 `prepared`/`uncertain` 操作，自动恢复 `ready`（版本递增一次）。
- 命令是幂等的：重复执行只会报告 `No pending Git operations`；退出码 `0` 表示已不再冻结，`1` 表示参数或数据错误（未知仓库返回 `NOT_FOUND`）。
- 收口后的 `RepositoryRefsChanged` 事件沿用原操作的 `actor_id`，审计链仍指向真正的推送者。

## 7. 失败与排障

| 现象 | 原因 | 处理 |
|---|---|---|
| clone 返回 401 并反复要求密码 | 令牌错误/过期，或 URL 未使用 Basic | 使用 `http://任意用户名:<token>@...`，确认令牌未过期 |
| clone 返回 404 | 无 `repository.read`、仓库不存在或处于 `provisioning` | 检查工程授权与仓库状态 |
| push 返回 404 | 无 `repository.write`，或授权刚被撤销 | 重新授予 Developer/Maintainer/Owner |
| `remote: hub: Non-fast-forward ...` | 默认分支非 fast-forward | 先 fetch/rebase；默认分支禁止强推 |
| `remote: hub: The default branch cannot be deleted` | 删除 `refs/heads/<default>` | 删除其他分支 |
| `remote: hub: Developers may update branches only` | 无 `refs.manage` 却推送 tag 等引用 | 由 Maintainer/Owner 推送 tag |
| 仓库 state 为 `reconciling` | 上一条写操作结果不可判定（混合 refs） | 停止服务后执行 `hub-admin repository reconcile`；确认 refs 后加 `--accept-current` 收口，见 6.1 |
| `/health/ready` 中 `git=false` | `git` 不在服务进程 PATH | 安装 Git 并确保服务环境 PATH 可见 `git-http-backend` |
| push 报 `hub-hook` 相关失败 | `hub-hook` 未与 `hub-server` 同目录部署 | 将 `hub-hook` 放到 server 可执行文件旁（安装规则已包含） |

`git` 需要支持 `git-http-backend`（常规 Git 发行版均自带）。服务账户必须对 `<data>/repositories` 有读写权限；hook 以服务账户执行，并直接打开 `<data>/db/hub.db`（WAL + 5 秒 busy timeout）。

## 8. 限制与后续

- 已实现仓库创建、列出、读取、改名、归档、恢复、删除与离线 purge，以及分支/标签的独立创建与 CAS 删除；仍未实现受控合并、配额、仓库级额外 ACL、Git LFS 与 SHA-256 仓库。
- 只支持 SHA-1 仓库（`object_format=sha1`），未提供 SHA-256 或 LFS。
- 请求体与 CGI 输出整体驻留内存；大仓库/大 push 需要流式适配或更严格配额。
- 令牌出现在 clone URL 中，私网内可接受；跨机器建议反向代理 TLS 并改用凭据管理。
- `pre-receive` 直接访问 SQLite 而不是经 Application：它需要在独立进程内以短事务重查权限；复用 Application 会引入额外的实例锁/迁移副作用。
- Windows/MSVC 尚未实测：Git for Windows 通过自带 `sh` 执行 hook，`hub-hook.exe` 路径由环境变量传入；需要在 Windows CI 上验证路径、换行与进程超时。
