# 09 传输层与 HTTP 接口

- 类型：Reference
- 读者：前端/Agent 接入方、后端开发
- 真相源：`src/transport/server.cpp`、`src/transport/server_common.cpp`、`src/transport/server_runtime.cpp`、`src/transport/server_identity.cpp`、`src/transport/server_agent.cpp`、`src/transport/server_jobs.cpp`、`src/transport/server_project.cpp`、`src/transport/server_attachment.cpp`、`src/transport/server_repository.cpp`、`src/transport/server_git.cpp`、`src/transport/server_json.cpp`、`api/openapi.json`、`docs/15`
- 最后核对：2026-12-07（API 0.8.0）

## 1. 服务器与背压

`RunHttpServer` 使用 Drogon 2 个 I/O 线程，并按路径分流到两个工作池：

| 路径 | 工作池 | 队列 |
|---|---|---|
| `/git/**` | 2 线程（长任务） | 16 |
| 其他 | 4 线程 | 128 |

队列满返回 429 `CAPACITY_LIMIT` 和 `Retry-After: 1`。唯一豁免是 `GET /health/live`：它在框架线程直接应答，不进入任何工作池，因此队列打满时存活探针仍返回 200（存活语义是“进程还在”，不是“还有余量”）。`/health/ready` 需要真正检查数据库/FTS5/Git，仍走工作池。收到 `SIGTERM`/`SIGINT` 时先停止两个池的入队并 drain 已接受工作（在途请求的响应仍可回写），drain 完成后才退出 Drogon 事件循环，最后关闭数据库并释放实例锁。

Drogon body 上限为 128 MiB（内存与传输同一上限）；应用 JSON 上限仍为 1 MiB。`/git/**` 在 JSON 检查之前分流，由 `git-http-backend` 处理二进制 pack。每个进入通配 handler 的请求生成 UUID request_id。应用 JSON 响应带 `X-Request-Id`、`Cache-Control: no-store`；401 另有 `WWW-Authenticate: Bearer`。Git 响应透传 CGI 的 `Content-Type`/`Cache-Control` 等头，并附带 `X-Request-Id`。

## 2. 已实现路由

### 观测与审计

两条新路由接在 `server.cpp::DispatchImpl`，不是未调用的 `server_auth.cpp` 分派器。

| 方法/路径 | 行为 |
|---|---|
| `GET /metrics` | 无认证，`text/plain; version=0.0.4; charset=utf-8`、X-Request-Id、no-store；固定低基数标签的进程内 Prometheus 指标；走普通 API 工作池，过载时也可能 429 |
| `GET /api/v1/audit` | 管理员专用，只读，Bearer 缺失/失效 401、非管理员 403；无 POST/PATCH/DELETE |

审计参数：limit 默认 50，1—200；cursor 为不透明字符串；actor/action/outcome/target 四字段精确匹配（组合 AND，字符串最多 128 字节），outcome 仅 success/denied/failure，空 actor 匹配匿名/系统。未知参数、非法游标、改变筛选条件后沿用游标均为 400。先认证再解析参数，不能用非法查询绕过权限。

返回 `{items:[{sequence,id,request_id,actor_id,action,outcome,target,occurred_at}],next_cursor:string|null}`。sequence 单调递增；首屏固定全表 sequence 上界，后续页按 sequence 升序 keyset 读取，排除翻页过程中新增行。游标绑定四个筛选字段（内部 a1:上界:位置:筛选摘要，不是 UUID），页大小可以改变。成功查询本身不写审计，防止自增噪声。`occurred_at` 为 UTC RFC3339；匿名/系统 actor_id、离线 request_id 用空串，不存令牌或用户名。

成功领域变更沿用 outbox 事件名作为 action（ProjectCreated/UserCreated/RepositoryRefsChanged/AttachmentCreated 等），target 为聚合 ID；独立保存而不是查询 outbox。初始化/登录/登出用 AdminInitialized/Login/Logout，target=session 或管理员 ID。登录凭据校验失败写匿名 Login/denied；HTTP ApiError/未知异常另记 HttpRequestRejected（target 为固定 transport 分类，不是原始路径；401/403=denied，其余=failure），hook 拒绝记 GitHookRejected。请求拒绝审计是 best-effort，存储异常只记 audit.write_failed，保留原响应；成功变更的审计失败则随事务一起回滚。队列/传输层拒绝只有日志/指标，不写数据库；读成功、clone/fetch 成功不逐条审计。

主服务每条请求完成日志使用同一 X-Request-Id；忽略客户端传入的 X-Request-Id。Git 请求携带该 ID 至 GitHttpRequest，再经 HUB_REQUEST_ID 进入 pre/post-receive，能关联 HTTP 日志、hook 文件日志和 RepositoryRefsChanged/GitHookRejected 审计。hook JSON 日志不进入 Git 响应，既有拒绝文案不变。

指标和健康探针同样公开，私网以外需反向代理限制。指标、stderr 与 hooks.jsonl 暂无内置持久指标、导出推送或日志轮转；审计暂无保留期清理/修改删除 API。

### 健康与会话

| 方法/路径 | 行为 |
|---|---|
| `GET /health/live` | 存活 |
| `GET /health/ready` | Database/FTS5/有效管理员就绪 |
| `POST /api/v1/auth/login` | 登录 |
| `POST /api/v1/auth/logout` | 撤销当前会话 |
| `GET /api/v1/me` | 当前 User + ETag |
| `POST /api/v1/me/password` | 验旧密码后修改并撤销全部会话 |

### 用户管理（管理员）

| 方法/路径 | 行为 |
|---|---|
| `GET/POST /api/v1/users` | UUID 游标分页 / 创建 |
| `GET/PATCH/DELETE /api/v1/users/{id}` | 详情 / 条件修改 / 条件软删除 |
| `POST /api/v1/users/{id}/password` | 条件重置密码 |
| `POST /api/v1/users/{id}/sessions/revoke` | 条件撤销全部会话 |

### 团队（管理员）

| 方法/路径 | 行为 |
|---|---|
| `GET/POST /api/v1/teams` | 分页 / 创建 |
| `GET/PATCH/DELETE /api/v1/teams/{id}` | 详情 / 条件修改 / 条件删除 |
| `GET /api/v1/teams/{id}/members` | 成员分页，ETag 为 Team version |
| `PUT/DELETE /api/v1/teams/{id}/members/{user_id}` | 条件加入/移除成员，返回新 Team |

### Agent service account（管理员）

| 方法/路径 | 行为 |
|---|---|
| `GET/POST /api/v1/service-accounts` | 分页 / 创建无密码 service account（Grant 角色为 viewer/reporter/developer/maintainer，不能 owner） |
| `GET/PATCH /api/v1/service-accounts/{id}` | 详情含 ETag / 非空条件更新 name、description、active；停用永久撤销所有 token，重新启用不复活 |
| `POST /api/v1/service-accounts/{id}/tokens/revoke` | 无正文，账号 If-Match；全撤销并推进账号版本，返回更新账号 + ETag |
| `POST /api/v1/service-accounts/{id}/tokens/{tokenId}/rotate` | 无正文，账号 If-Match；原子换 token ID 并撤销旧 token，不延长 expires_at；200 平铺凭据 + 账号新 ETag + no-store |
| `GET/POST /api/v1/service-accounts/{id}/tokens` | token 元数据分页 / 签发带读或受限写 scope 的 token；201 仅在本次返回 `access_token` |
| `DELETE /api/v1/service-accounts/{id}/tokens/{tokenId}` | 立即撤销，204 |

token 签发要求 service account 已通过 Grant 获得目标工程角色；scope 支持 `project.read`、`repository.read`、`repository.write`、`repository.refs.manage`，写 scope 必须绑定显式 `repository_ids`，且 `refs.manage` 必须同时包含 `repository.write`。`hub_agent_*` token 可用于 REST 读和 Git `Basic` clone/fetch；受限写入可用于 REST commit/refs 与 Git push，但只能写显式授权仓库的 `refs/heads/agent/*`，必须使用 CAS，默认分支/tag/force push/附件/平台管理仍拒绝；Agent Job owner API 使用下述专用 scopes。

### 构建 Job 与 Runner

| 方法/路径 | 行为 |
|---|---|
| `GET/POST /api/v1/runners` | 人类管理员 runner 分页 / 签发 `hub_runner_*`（明文仅本次，ETag + no-store；创建字段仍为 name/platform/labels） |
| `GET/PATCH /api/v1/runners/{id}` | 详情含 ETag / 非空条件更新 name/platform/labels/max_concurrency/status，max_concurrency 1—64 |
| `POST /api/v1/runners/{id}/credentials/rotate` | 无正文 + If-Match；200 平铺 CreatedJobRunner + 新 ETag + no-store，旧凭据立即失效；disabled 可轮换但不启用 |
| `GET /api/v1/runners/{id}/attempts` | 人类管理员只读分页；仅 leased/running 且未过期 attempt；无续租、回收或备份 barrier 副作用 |
| `POST /api/v1/runner/claim` | runner 凭据领取 queued Job；无任务 204 |
| `POST /api/v1/runner/attempts/{id}/start` | `X-Fencing-Token` 校验后 leased→running |
| `POST /api/v1/runner/attempts/{id}/heartbeat` | 续租并返回 `cancel_requested` |
| `POST /api/v1/runner/attempts/{id}/logs` | `{sequence,stream,text}`，按 attempt+fencing 幂等写入 |
| `POST /api/v1/runner/attempts/{id}/result` | 终态 succeeded/failed/canceled/unknown |
| `GET /api/v1/runner/attempts/{id}/source` | 固定 commit 的 tar 快照 |
| `POST /api/v1/runner/attempts/{id}/artifacts` | 原始字节 + `X-Artifact-Name`，≤100 MiB |
| `GET/POST /api/v1/repositories/{id}/jobs` | `repository.read` 列表 / `repository.write` 创建（固定 `commit_oid`，pipeline 默认 `.hub/pipeline.json`） |
| `GET /api/v1/jobs/{id}`、`GET .../logs`、`GET .../artifacts` | `repository.read`；日志按 sequence 游标 |
| `POST /api/v1/jobs/{id}/cancel` | `repository.write`；只置 `cancel_requested`，不声称进程已停止 |
| `GET /api/v1/artifacts/{id}[/content]` | 元数据 / 原始字节，`repository.read` |

### 环境、发布与部署（schema 15）

| 路由 | 授权与行为 |
|---|---|
| `POST /api/v1/repositories/{id}/releases` | `repository.write`；固定 succeeded build Job 的制品快照并重算 SHA-256；201 + Location |
| `GET /api/v1/releases/{id}`、`GET /api/v1/repositories/{id}/releases` | `repository.read`；UUID keyset 分页 |
| `POST|GET /api/v1/projects/{id}/environments` | 创建人类 `project.manage`，列表 `project.read` |
| `GET|PATCH|DELETE /api/v1/environments/{id}` | 读取 `project.read`；修改/删除人类 `project.manage` + If-Match |
| `POST|GET /api/v1/environments/{id}/deployments` | 创建人类 `project.manage`；列表 `project.read` |
| `GET /api/v1/deployments/{id}` | `project.read`；返回事件序列 |
| `POST /api/v1/deployments/{id}/cancel` | 人类 `project.manage` + If-Match；queued 取消，claimed/running advisory |
| `POST /api/v1/deployments/{id}/reconcile` | 人类 `project.manage` + If-Match；仅 unknown |
| `POST /api/v1/deployments/{id}/rollback` | 人类 `project.manage` + If-Match；201 创建新 queued rollback |

环境/部署单实体响应带 ETag；环境与部署创建带 Location。部署创建从 release commit 读取 `.hub/deploy.json`，校验 argv 步骤与可选 `health_check`，保存为 `kind=deploy` Job；claim 使用环境的 platform/labels 路由。OpenAPI 的 `Job.kind` 枚举已扩展为 `build|deploy`。CLI 尚未暴露这些命令。

生命周期管理（含活动 attempt 查询）仅允许人类管理员，有效 Agent/Runner 凭据返回 403。ServiceAccount/Runner 条件修改、全撤销和轮换均以对应实体 ETag 为条件；token 轮换用**账号版本**。缺失/格式错误/旧 If-Match 为 428/400/409 `VERSION_CONFLICT`。Runner ready/draining/disabled 可任意显式切换；draining 不接新 claim 但可回报已有有效 attempt，disabled 拒绝全部执行凭据使用，轮换不改变状态。

服务端校验 pipeline：`version=1`、1—50 个 step、`executable` + `args`、`timeout_seconds` 1—3600、可选 `artifact_paths`；拒绝未知字段和隐式 shell。Runner 只能读自己的 attempt；旧 attempt/fencing 返回 409 `STALE_ATTEMPT`。人类 Job 权限保持不变。Agent 查询要求 `repository.read` + `job.read`；制品列表/详情/下载另需 `artifact.read`；创建要求 `repository.read` + `job.run`，取消要求 `repository.read` + `job.cancel` 且 Job 由同一 service account 创建。执行/取消 scope 必须绑定显式仓库，当前 Grant 必须为 developer/maintainer；`project_ids` 不扩大执行范围。所有读/写均按所属仓库 ACL 校验，越权 404。Job 新增结构化 `actor`，人类兼容 `actor_id` 不变；Agent 的兼容 actor 字符串为 `service_account:<id>`。Agent 不可 claim/start/heartbeat/log/result/source/upload 或管理 Runner。

### 工程与授权

| 方法/路径 | 行为 |
|---|---|
| `GET/POST /api/v1/projects` | 可见工程分页 / 创建 |
| `GET/PATCH /api/v1/projects/{id}` | 详情 / Owner 条件修改 |
| `GET/POST /api/v1/projects/{id}/grants` | Owner/管理员分页或增加授权 |
| `GET /api/v1/projects/{id}/capabilities` | 当前已实现 action |
| `DELETE /api/v1/grants/{id}` | Owner/管理员条件删除授权 |

### 仓库与 Git

| 方法/路径 | 行为 |
|---|---|
| `GET/POST /api/v1/projects/{id}/repositories` | `repository.read` 分页 / `repository.create` 创建 |
| `GET /api/v1/repositories/{id}` | `repository.read` 详情 |
| `PATCH /api/v1/repositories/{id}` | `repository.write`（`default_branch` 另需 `repository.refs.manage`） |
| `POST /api/v1/repositories/{id}/archive` | `project.manage`，`ready→archived` |
| `POST /api/v1/repositories/{id}/restore` | `project.manage`，`archived→ready` |
| `DELETE /api/v1/repositories/{id}` | `project.manage`，回收站软删除，204 |
| `GET /api/v1/repositories/{id}/refs` | `repository.read`，分支与标签列表（只读） |
| `POST /api/v1/repositories/{id}/refs` | `repository.refs.manage`，创建分支或标签（目标 OID 必须存在） |
| `DELETE /api/v1/repositories/{id}/refs` | `repository.refs.manage`，使用 `expected_oid` CAS 删除（默认分支受保护） |
| `GET /api/v1/repositories/{id}/commits` | `repository.read`，`ref`/`limit`/`offset` 分页（只读） |
| `GET /api/v1/repositories/{id}/commits/{oid}` | `repository.read`，提交详情与文件统计（只读） |
| `GET /api/v1/repositories/{id}/tree` | `repository.read`，`ref`/`path` 单层目录（只读） |
| `GET /api/v1/repositories/{id}/blobs/{oid}` | `repository.read`，base64 文件内容（只读） |
| `GET /api/v1/repositories/{id}/diff` | `repository.read`，`base`/`head` 两点差异（只读） |
| `POST /api/v1/repositories/{id}/commits` | `repository.write`，批量文件提交 + ref CAS，201 |
| `POST /api/v1/repositories/{id}/knowledge/commits` | `repository.write`，限知识目录与扩展名的同一提交实现 |
| `GET /api/v1/repositories/{id}/knowledge/tree` | `repository.read`，知识页导航（只读） |
| `GET /api/v1/repositories/{id}/knowledge/page` | `repository.read`，Markdown 原文与 title（`ref` 或 `oid`） |
| `GET /api/v1/repositories/{id}/knowledge/search` | `repository.read`，`q`/`limit`，只搜默认分支索引 |
| `GET /api/v1/repositories/{id}/knowledge/index-status` | `repository.read`，索引代与 `empty/ready/stale/error` |
| `POST /api/v1/repositories/{id}/attachments` | `repository.write`，multipart 单文件上传（≤100 MiB），201 + Location |
| `GET /api/v1/attachments/{id}` | `repository.read`，附件元数据与 ETag |
| `GET /api/v1/attachments/{id}/content` | `repository.read`，二进制下载，忽略 Range |
| `DELETE /api/v1/attachments/{id}` | `project.manage`，If-Match 软删除；对象保留 7 天 |
| `GET /git/{id}.git/info/refs?service=...` | Smart HTTP ref 广告（Basic token） |
| `POST /git/{id}.git/git-upload-pack` | clone/fetch |
| `POST /git/{id}.git/git-receive-pack` | push（写权限，hook 二次准入） |

其他路径返回标准 404。注册的方法集合仍含 OPTIONS/HEAD，但没有 CORS 或 HEAD 业务语义。

## 3. JSON 解析

`ParseObject`：

1. Content-Type 去参数、尾空白并转小写后必须为 `application/json`；
2. body 不得超过 1 MiB；
3. 验证 UTF-8（拒绝超长、代理区和越界码点）；
4. JsonCpp 禁注释、尾逗号、多余根内容、重复 key，stackLimit=64；
5. 根必须是 object；
6. 拒绝允许列表外字段。

`RequiredString`、`OptionalString` 和 `OptionalBool` 不做类型转换。Application 再做字节长度、枚举、资源存在性和角色校验。

## 4. 认证、版本与分页解析

- Authorization 必须精确以 `Bearer ` 开头；令牌不得含空白且最长 512，Application 进一步要求 64 hex。
- `/git/**` 使用 `Basic base64(任意用户名:令牌)`；解码失败、缺少 `:` 或令牌无效统一返回 401 与 `WWW-Authenticate: Basic realm="hub"`。用户名不参与身份判定。
- If-Match 必须是单个强 ETag `"vN"`，N 从 1 开始且小于 INT64_MAX。缺失 428；弱 ETag、`*`、多值、前导零或溢出为 400。
- `Limit` 只接受 `limit/cursor` 查询参数，limit 默认 50，范围 1—200。
- User/Team/Member/Grant 的 `Cursor` 必须是 UUID；Project 游标交由 Application 校验 `<milliseconds>:<uuid>`。
- 路径 UUID 在 transport 和 Application 双重验证。

## 5. 序列化与 ETag

- `UserJson`：id、username、is_admin、active、deleted、version、created_at。
- `TeamJson`：id、name、description、version、created_at。
- `GrantJson`：主体、资源、role、version、created_at。
- `ProjectJson`：slug、名称、状态、version、created_at。
- `RepositoryJson`：`project_id/slug/name/description/default_branch/object_format/state/version/created_by/created_at/clone_url`（相对路径 `/git/<uuid>.git`）。
- `EntityResponse` 为有 version 的单实体统一加 ETag。
- `PageJson` 统一输出 `{items,next_cursor}`。
- `NoContent` 保证 204 无 body。

## 6. 错误边界

`ApiError` 按其 status/code 输出统一封套；其他 `std::exception` 只返回 500 `INTERNAL_ERROR`，不暴露 SQL、路径或异常正文。

| 状态 | 常见 code |
|---|---|
| 400 | `INVALID_ARGUMENT` |
| 401 | `UNAUTHENTICATED` |
| 403 | `PERMISSION_DENIED` |
| 404 | `NOT_FOUND` |
| 409 | `ALREADY_EXISTS`、`ALREADY_INITIALIZED`、`VERSION_CONFLICT`、`LAST_ADMIN`、`LAST_OWNER` |
| 413/415/428/429 | `PAYLOAD_TOO_LARGE`、`UNSUPPORTED_MEDIA_TYPE`、`PRECONDITION_REQUIRED`、`CAPACITY_LIMIT` |
| 503 | `DATABASE_BUSY`、`STORAGE_UNAVAILABLE`、`SCHEMA_VERSION_UNSUPPORTED`、`GIT_UNAVAILABLE`、`GIT_STORAGE_ERROR`、`PROCESS_TIMEOUT`、`PROCESS_OUTPUT_LIMIT` |

Drogon 在建立完整请求前拒绝超 128 MiB、协议错误或断连时，可能不经过应用封套；客户端必须把它作为传输失败处理。Git 路径的错误可能是 `git-http-backend` 的纯文本 CGI 响应，而不是 JSON 封套。

## 7. OpenAPI 同步规则

`api/openapi.json` 当前声明 77 个 path、106 个操作、API 版本 0.10.0，其中 `/git/{repository}.git/*` 三条只描述 Smart HTTP 的状态与文本响应。HTTP 测试对每次声明内 REST 请求执行：路由存在、状态响应 schema、必需响应头、类型、枚举、UUID/date-time、additionalProperties 和 UTF-8 字节扩展检查。

新增/修改路由必须在同一变更中同步：

1. Application 用例；
2. `Dispatch` 严格解析；
3. OpenAPI path/schema/response headers；
4. HTTP 成功、越权、错误输入与版本测试；
5. `docs/15`。

## 8. 当前缺口

无 CORS、HEAD、认证专用限流、浏览器 cookie 会话与流式响应；请求安全元数据日志、独立审计查询和内存指标已实现（见 §2）。附件上传是唯一 multipart 入口（传输层整体缓冲），其他文件读写只经由 `commits`/`tree`/`blobs`。Git Smart HTTP 的请求体与 CGI 输出仍整体缓冲；大仓库/大 push 需要流式适配。Git 认证复用 8 小时会话令牌，尚无独立 PAT/scope。`/health/ready` 仍每次执行 FTS5 DDL。
