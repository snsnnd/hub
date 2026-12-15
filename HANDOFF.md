# Hub 接手文档（Agent Handoff）

- 更新日期：2026-12-16
- 当前版本：Hub 0.5.0，数据库 schema 17，OpenAPI 0.12.0（83 个 path / 117 个操作）
- 当前状态：Linux 上可运行、可真实 clone/fetch/push 的模块化单体后端，附独立 Web 前端；Windows/MSVC 未实测
- 适用读者：下一个接手本仓库的 Agent 或工程师

## 0. 30 秒摘要

Hub 是一个 C++20 私网研发平台后端（Drogon + SQLite + OpenSSL）。当前已实现：

1. 本地人类账号全生命周期、会话、团队、团队成员；
2. 工程（Project）元数据的创建/列表/详情/条件更新；
3. 五种工程角色（owner/maintainer/developer/reporter/viewer）与个人/团队权限并集、最后管理员/Owner 保护；
4. **真实 Git 仓库托管**：仓库创建/列表/详情，官方 `git-http-backend` 提供 Smart HTTP clone/fetch/push；
5. 推送准入与审计：pre/post-receive、权限撤销即时生效、默认分支保护、操作结果复核与 `reconciling` 冻结，以及离线解冻命令 `hub-admin repository reconcile`；
6. **仓库历史与 refs API**：`GET refs`、提交分页、commit 详情（含逐文件增删行）、`tree`、`blob`（base64）、`diff`（两点比较）；`POST|DELETE refs` 提供分支/标签创建与 CAS 删除；
7. **批量文件提交与知识库**：`POST .../commits`（add/update/delete/rename，单提交 + `expected_head_oid` CAS）与 `.../knowledge/commits` 门面；`GET .../knowledge/tree|page|search|index-status`；push 或提交改变默认分支后同步重建 FTS5 trigram 索引（中文 ≥3 字字面匹配，1—2 字退化为 LIKE）；
8. **本地附件与对象存储**：`POST /api/v1/repositories/{id}/attachments`（multipart 单文件 ≤100 MiB）、`GET|DELETE /api/v1/attachments/{id}`、`GET .../content`；元数据在 `file_attachments`（schema 6），正文在 `data/objects/<k0k1>/<k2k3>/<key>`，软删除保留 7 天，仓库 purge 联动清理；
9. **`hub-cli` 在线命令行**：管理运维、浏览查询、知识库查询、附件上传下载、发布/环境/部署、clone/fetch/push 能力，全部复用同一 OpenAPI，不直连数据库。
10. **结构化日志 / 审计 / 指标最小闭环**：JSON Lines 安全元数据日志、线程局部 request context、schema 7 独立 append-only `audit_events`、管理员 `GET /api/v1/audit` 快照 cursor 分页与四字段筛选、公开 `GET /metrics` 内存 Prometheus text；Git HTTP→hook 的 HUB_REQUEST_ID 能关联日志/审计。
11. **Agent service account 与 token（schema 8—10）**：管理员创建 service account，授予 viewer/reporter/developer/maintainer Grant 后签发 `hub_agent_*` opaque token；token 只存 SHA-256 摘要，支持 `project.read`/`repository.read`/`repository.write`/`repository.refs.manage` scope、显式 project/repository 资源限制、过期与即时撤销。REST 与 Git Basic fetch/clone 共用认证；显式授权仓库可通过 REST commit/refs 和 Git push 写入 `refs/heads/agent/*`，必须 CAS，不能写默认分支、tag、force push 或管理平台资源。
12. **持久构建 Job 与 hub-runner（schema 9—11）**：固定 commit 的 Job、日志、制品与 claim/lease/fencing/attempt 已实现；Runner 支持 platform/labels 定向匹配和 draining 不接新任务；`hub-runner` 导出固定 commit 的源码 tar、执行 `.hub/pipeline.json` 的 argv 步骤（无隐式 shell）、上传日志与制品。Windows 进程树/取消路径已有跨平台代码和 Linux 回归，但 Windows/MSVC 原生构建与运行仍未验证。
13. **跨仓库知识库检索**：新增 `GET /api/v1/knowledge/search`，复用 FTS5 trigram/LIKE，先按当前 Principal 和 Agent 资源范围过滤可读仓库，再返回 repository/project/source/blob OID；单仓库接口保持兼容。

14. **Agent Job owner API（schema 12）**：专用 `job.read`/`job.run`/`job.cancel`/`artifact.read` scopes 与每次所属仓库 ACL 检查；Agent 执行/取消绑定显式仓库和 developer/maintainer Grant，取消仅限同一 service account 的 Job。Job 返回结构化 actor，兼容人类 actor_id；数据库保留互斥人类/服务账号 FK、旧 Job/attempt/log/artifact。Agent 不能访问 Runner 执行/管理端点；附件、部署、Job 幂等键及新增 source owner API 不在本阶段。

15. **Agent 附件支持（schema 13）**：在共享 schema 12 上前向迁移附件 creator 双外键，响应结构化 `creator={kind:user|service_account,id}`，兼容人类 creator_id、Agent 用 service_account:<id>；独立 `attachment.read`/`attachment.write` scopes，写仅显式目标 repository_ids + developer/maintainer Grant。增加 ready 附件 UUID keyset 列表，每次重校验 token/Grant/仓库；删除仍仅人类 project.manage。保留 100 MiB 文件 / 128 MiB 请求体上限，上传下载整体缓冲，非流式；不增加 Runner 管理、部署或 Job API。

16. **环境 / 发布 / 部署（schema 15）**：`platform_environments`、`platform_releases`、`platform_release_artifacts`、`platform_deployments`、`platform_deployment_events`；Job `kind` 扩展为 `build|deploy`。发布要求同仓库已成功 build Job，服务端逐制品重算 SHA-256 并保存不可变快照；环境使用 Runner 相同的 platform/labels 目标语法，创建/修改/删除/部署/回滚/取消/对账均要求人类 `project.manage`（Agent 403，非成员 404）。部署从 release commit 读取并校验 `.hub/deploy.json`（version=1、1—50 个 argv step、可选 argv `health_check`，拒绝未知字段与 shell/环境/URL），作为 `kind=deploy` Job 交给 `hub-runner` 执行；health check 失败为 `HEALTH_CHECK_FAILED`。lease 过期使部署和环境进入 `unknown` 并阻止新部署，必须由运维 `POST /deployments/{id}/reconcile` 显式收口；不自动重试。成功部署/回滚后才切换 `current_release_id`，`previous_release_id` 保留旧发布。

17. **Web 前端与安全分片上传（schema 17）**：从用户提供的 bundle 整合 `web/`，独立 React/Vite 构建，生产通过同源静态服务器反代后端；不嵌入 `hub-server`。修正 labels 字典、版本化 mutation 的 If-Match、用户/团队/Runner 创建契约、暂存变更的分支与基线绑定，以及内容指纹恢复。上传会话落库绑定发起 Principal、仓库、文件名/类型/声明大小；512 MiB 文件、8 MiB 分片、24 小时闲置到期，精确 offset 追加、并发串行、启动时回滚未确认尾部；每身份 8 会话/2 GiB、每仓库 4 GiB、全局 128 会话/8 GiB 暂存保留容量。过期临时文件在启动及新会话初始化前回收；完成阶段流式 SHA-256，下载改为文件响应。详见 [Web 使用与边界](web/README.md)。

未实现：PR/评审（用户明确暂缓）、Agent 附件删除/平台管理、任意 shell/主机/路径/凭据注入、部署 unknown 后自动重试、租约/fencing 之外的远端恰好一次保证、Git tag 自动嵌入发布、复杂多 Runner 调度、向量/语义检索、所有 Web 列表的完整翻页控件。FTS5 仍是知识库检索默认实现。


不要把 `docs/00–13` 与 `docs/15 §4` 中的规划当成已实现；代码与测试、`api/openapi.json`、Wiki（`docs/wiki/`）才是现状真相源。文档分工与冲突处理见 `docs/00` 第 1 节。

## Web 整合验证（2026-12-16）

- 使用锁文件 `npm ci`，`npm test` 33/33 通过（版本化 mutation、上传内容指纹/响应丢失恢复、直接对照 OpenAPI 的 17 项请求契约）；`npm run typecheck`、`npm run build` 成功，`npm audit` 0 漏洞。
- Linux Debug 最终全部 target 构建成功；CTest 6/6 通过：core 86.40s、process 2.16s、runner-lifecycle 26.86s、HTTP 137.81s、CLI 38.03s、performance 21.95s，总计 313.30s。
- 新增 schema 16→17、会话重启恢复/未确认尾部回滚、并发精确 offset、容量限制/运行时回收、仓库 purge 联动清理、跨 Principal/仓库隔离、Agent scope 和真实 4 MiB HTTP 分片/内容摘要回归。OpenAPI 为 83 paths / 117 operations，631 个内部引用全部可解析。
- 首轮全套曾在 SSH HTTP 用例建立本地连接时超时；未通过修改超时或重试测试掩盖，随后两轮完整 CTest 均 6/6。命令包装器结尾的临时 cwd 缺失仍可能给出 exit 1，以 CMake/CTest 自身输出为准。
- Web 构建仍有主 JS chunk 超过 500 kB 的非阻断警告；未执行真实浏览器逐页验收、Windows/MSVC、Release 或 sanitizer 验证。生产静态文件位于 `web/dist/`，不自动启动/替换运行中的服务；部署方式与已知 UI 边界见 `web/README.md`。

## 本轮环境/发布/部署验证（2026-12-07）

- Linux Debug（WSL Ubuntu 22.04，`/mnt/d/hub/out/build/linux-debug`）构建全部 target 成功。
- `hub-core-tests` 通过全部既有用例并新增 `TestDeployments`：release 发布校验（同仓库 succeeded build、重复标签、artifacts SHA 篡改）、环境 CAS/ACL、部署 claim→running→succeeded/failed 状态机、lease 过期 unknown、reconcile(failed/succeeded)、rollback CAS、按环境 platform/labels 路由、跨工程读取隔离。
- `runner_e2e.py` 在原有制品/取消/异常用例上新增 health_check 成功与 `HEALTH_CHECK_FAILED` 失败用例并通过。
- HTTP `http_e2e.py` 31 个用例全部通过（新增 `test_29` 真实 build + 真实 deploy + health check 失败、`test_30` 生命周期/unknown/reconcile/rollback/cancel/删除冲突/Agent 403，全部经 OpenAPI schema 校验）。
- OpenAPI 77 paths / 106 operations，`Job.kind` enum 扩展为 build|deploy；新路径与响应 schema 与真实序列化一致。
- CLI 后续切片已补齐 `release`/`environment`/`deployment` 命令组与 `tests/cli_e2e.py` 的 3 个 E2E 用例（真实 server+runner）；`ctest -R '^hub-cli$'` 通过。未创建 Git commit，Windows/MSVC 未验证。

## 本轮 Agent Job Phase 1 验证（2026-12-07）

- Linux Debug 构建 `hub-core-tests`、`hub-server`、`hub-admin`、`hub-hook`、`hub-runner` 成功。仅运行 focused `hub-core` / `hub-http`：2/2 通过，分别 102.84s / 173.30s，总计 173.34s；HTTP 为 26 用例。
- 首轮发现 claim 的新 actor 投影导致 pipeline 列偏移，已修复；旧 `hub-hook` 二进制曾拒绝 schema 12，重建匹配二进制后上述复测全部通过。OpenAPI 63 paths / 401 内部 ref、Job/ClaimedJob actor、8 Agent scopes 与 Python 测试语法检查通过。
- 无新增附件、Runner 管理、部署、Job 幂等键或 source owner API；未执行不相关套件，Windows/MSVC 未验证。环境的尾部 cwd wrapper 缺失可让工具报告 exit 1，构建与 CTest 自身均显示成功。未创建 Git commit。

## 本轮观测闭环说明（2026-12-07）

- **真实路由**：`src/transport/server.cpp::DispatchImpl` 直接接 `/metrics` 与 `/api/v1/audit`；未依赖未调用的 auth dispatcher。公共旧接口签名/响应不变；GitHttpRequest 末尾增加可选 request_id。
- **schema 7**：v1—v6 迁移原样保留，只追加 audit_events（sequence/id/request_id/actor_id/action/outcome/target/occurred_at）、四字段索引与防 UPDATE/DELETE 触发器；无资源外键，历史不随账号/仓库物理清理消失；不从 outbox 回填伪造历史。schema >13 拒绝打开。
- **schema 8**：v1—v7 原样保留；新增 `iam_service_accounts`、`iam_agent_tokens`、`iam_agent_token_scopes`、`iam_agent_token_projects`、`iam_agent_token_repositories`，并把 `iam_grants.subject_type` 扩展为 `service_account`。Agent token 明文只在创建响应出现一次，库中仅存 64 位 SHA-256；过期或撤销立即生效。service account 的 `active=0` 也会在认证时拒绝，但当前没有停用/删除管理端点。
- **schema 9**：v1—v8 原样保留；新增 `job_runners`、`job_jobs`、`job_attempts`、`job_logs`、`job_artifacts`。Job 固定 `commit_oid` 与 pipeline 快照；claim 在 `BEGIN IMMEDIATE` 中选取 queued、递增 attempt 与 fencing token、写入 lease；heartbeat/start/log/result 均按 runner+attempt+fencing 条件更新，旧凭证 409 `STALE_ATTEMPT`；过期 lease 在下一次 claim 时扫描为 `expired` 并把 Job 置 `failed/LEASE_EXPIRED`。
- **schema 10**：重建 `iam_grants` 约束以支持 service-account 的 viewer/reporter/developer/maintainer，扩展 Agent write/ref scopes，并使 `git_operations.actor_id` 支持 `service_account:<id>`；保留历史 Git operation/ref 数据和旧只读 token。
- **schema 11**：为 `job_runners` 增加 platform 能力并保留旧 labels；pipeline 快照可声明 platform/labels，claim 在事务中按平台精确匹配和 labels 子集匹配，旧无约束 pipeline 继续兼容。
- **事务**：AppendEvent 向 outbox 与独立 audit 同事务 INSERT；外层业务事务回滚则都回滚。初始化、Login/Logout、附件创建/删除直接追加审计并与元数据同事务。HTTP ApiError/未知异常、登录校验失败、hook 拒绝另写 best-effort 失败审计，不替换原错误。队列/框架级拒绝仅日志/指标；成功读请求不逐条审计。
- **审计查询**：管理员；默认 limit=50，1—200；actor/action/outcome/target 精确组合筛选，outcome=success|denied|failure；按 sequence 升序，首屏固定上界；cursor 不透明且绑定筛选，可改 limit；next_cursor=null 表示结束。匿名 actor/离线 request_id 为 ""。只读，无更新删除或清理接口。
- **日志/关联**：server stderr 输出安全元数据 JSON Lines（框架/原先人类诊断仍可混合存在），HTTP 完成、容量拒绝、错误、启动停止、Git/process 失败均有事件；不写 what()/请求正文/原始 URL/查询/凭据/Git pack/附件正文/进程参数输出。服务端 UUID 与 X-Request-Id、错误封套一致；忽略客户端自带 ID；经 HUB_REQUEST_ID 传给 hooks，后者可缺失以兼容旧调用。hooks JSON 单独写 `<data>/logs/hooks.jsonl`（sink 不可用则丢弃，绝不回落到协议 stderr）。
- **指标**：公开 text/plain Prometheus 0.0.4；请求计数/含排队延迟 histogram/在途 gauge、队列拒绝、子进程失败。仅固定 transport/status_class/queue 标签，无 actor/request/path/repository 标签。内存计数重启归零；主进程不汇总 hook 子进程指标；Git 正常负向探测的非零退出也计 process failure，不是业务故障总量。走普通工作池，过载也可能 429。
- **边界**：未引入依赖；Agent 可对显式授权仓库执行受限分支写入，但不支持 Agent 附件删除/平台管理；环境部署/启动/健康检查/回滚、PR/评审、日志轮转、指标持久化或审计保留期仍未实现。同步知识库 reindex、持久构建 Job 与 `hub-runner` 已在本轮追加。审计是本机 append-only，不是能抵御数据库管理员改 schema 的防篡改账本；需外部限制 metrics 网络访问、安排日志轮转/备份。Runner 以本机受信任进程运行，pipeline 可执行仓库内声明的任意 argv，但无隐式 shell。
- **测试入口**：新增 `tests/core_observability_tests.cpp` 和 `tests/http_suite/observability.py`（真实 Git push/hook、日志脱敏/关联、稳定分页、真实写锁填满队列验证 429/live 豁免）；CMake 已加入 core 源和测试源。Debug 命令为 `cmake --preset linux-debug`、`cmake --build --preset linux-debug`、`ctest --preset linux-debug --output-on-failure`。最终 Linux Debug CTest：hub-core 59.38s、hub-http 91.35s（23 用例，含真实 `hub-runner` 构建）、hub-cli 36.91s（12 用例），3/3 通过，总计 187.64s；Linux Release 同套件 3/3 通过（59.18 / 91.16 / 39.46s）；Debug + ASAN/UBSAN 的 hub-core 通过（65.54s）。命令尾随 cwd wrapper 缺失可能使工具报告 exit 1，CTest 自身明确为 100% pass。Windows/MSVC 本轮未执行。

## 1. 用户目标与约束

- 使用 C++/C 构建自己的私网代码仓库与研发协作平台，当前只做后端，前端以后用其他语言。
- 最终功能：权限分配、工程管理（仓库/文件/Git）、仓库内知识库、Agent 访问、多人协作、工程快速部署。
- 用户明确说过：**“可以不考虑安全性，不是暴露到公网，是私网内使用”**。这不等于可以写出明显漏洞，而是不要为公网级防护过度设计；鉴权、参数绑定、密码哈希仍必须正确。
- **“快速部署”指工程构建/制品/发布/启动/健康检查/回滚，不是安装 Hub 自身。**
- 用户已决定：**PR/人工评审/自动检查/AI 评审暂缓**，不要主动实现。
- 工作方式：先调研、按功能写设计文档，再实现；不擅自改 PostgreSQL、拆微服务、做前端、安装全局软件、创建 git 提交（本目录目前也不是 git 仓库）。

## 2. 当前可执行能力

| 能力 | 入口 | 说明 |
|---|---|---|
| 初始化管理员 | `hub-admin init` | 仅库中无用户时成功；密码从 stdin 读 |
| 登录/登出/改密 | `/api/v1/auth/*`、`/api/v1/me/password` | 8 小时会话；账号写入撤销全部会话 |
| 账号管理 | `/api/v1/users*` | 管理员；分页、改名、管理员/启停、重置密码、撤销会话、软删除 |
| 团队 | `/api/v1/teams*` | 管理员；团队版本与成员 PUT/DELETE |
| 角色授权 | `/api/v1/projects/{id}/grants`、`/api/v1/grants/{id}` | user/team 授权，动作并集，LAST_OWNER 保护 |
| 工程 | `/api/v1/projects*` | 创建/列表/详情/PATCH；Owner 或管理员修改 |
| 仓库 | `/api/v1/projects/{id}/repositories`、`/api/v1/repositories/{id}` | `repository.create/read`；状态 ready/reconciling/archived；`PATCH` 改 name/slug/description/default_branch |
| 仓库生命周期 | `/api/v1/repositories/{id}/archive`、`.../restore`、`DELETE /api/v1/repositories/{id}` | `project.manage`；归档只读、删除进 `trash/` 并立即 404 |
| 仓库 refs 写入 | `POST|DELETE /api/v1/repositories/{id}/refs` | `repository.refs.manage`；分支/标签创建、expected OID CAS 删除、默认分支保护；写入 `git_operations` 并复核确认 |
| 仓库只读历史 | `GET /api/v1/repositories/{id}/refs`、`commits`、`commits/{oid}`、`tree`、`blobs/{oid}`、`diff` | `repository.read`；只读、无副作用；空仓库 refs/commits 为空 |
| 批量文件提交 | `POST /api/v1/repositories/{id}/commits` | `repository.write`；upsert/delete/rename 单提交 + ref CAS；409 `REF_CONFLICT`；写 `git_operations` 与 `RepositoryRefsChanged` |
| 知识库 | `/api/v1/repositories/{id}/knowledge/{tree,page,search,index-status,commits}` | `repository.read` 读、`repository.write` 写；默认 `.hub/knowledge` + `md`，可用 `--knowledge-root/--knowledge-extensions` 配置；push/提交后同步重建索引 |
| 附件 | `GET|POST /api/v1/repositories/{id}/attachments`、`/api/v1/attachments/{id}[/content]` | 人类 repository.write 上传、repository.read 列表/读取、project.manage 删除；Agent attachment.read/write 独立 scopes，写仅显式仓库；multipart ≤100 MiB，缓冲非流式 |
| Git | `/git/{uuid}.git/...` | Basic(password=会话令牌或 Agent token)；人类 clone/fetch/push；Agent clone/fetch 与显式授权仓库的受限 push 可用，只能写 `refs/heads/agent/*` | 
| Agent token | `POST|GET /api/v1/service-accounts`、`POST|GET .../tokens`、`DELETE .../tokens/{id}` | 管理员创建 service account 与 Agent token；scope 支持读和受限写，写 scope 必须绑定显式 repository_ids，过期与即时撤销；REST 读写与 Git fetch/push 共用授权判定 |
| 构建 Job | `POST|GET /api/v1/repositories/{id}/jobs`、`GET /api/v1/jobs/{id}[/logs|/artifacts]`、`POST .../cancel` | `repository.write` 创建/取消，`repository.read` 查询；固定 commit + pipeline 快照；日志与制品查询 |
| Runner | `GET|POST /api/v1/runners`、`POST /api/v1/runner/claim`、`POST /api/v1/runner/attempts/{id}/{start,heartbeat,logs,result,artifacts}`、`GET .../source` | 管理员签发 `hub_runner_*`；claim/lease/fencing/attempt；`hub-runner` 执行 argv 步骤、上传日志与制品（≤100 MiB） |
| 推送保护 | `hub-hook` pre/post-receive | 默认分支禁删除/禁 non-FF；撤权即时生效；tag 需 refs.manage |
| 健康检查 | `/health/live`、`/health/ready` | ready 报告 database/fts5/initialized/git；live 不经过工作池 |
| 指标 | `GET /metrics` | 公开 Prometheus 0.0.4 text，固定低基数 transport/status_class/queue 标签；内存累计、重启归零 |
| 审计 | 管理员 `GET /api/v1/audit` | schema 7 独立 append-only 元数据；actor/action/outcome/target 精确筛选，limit 1—200、快照 cursor；无修改删除 |
| 仓库解冻 | `hub-admin repository reconcile` | 停服后复核 `uncertain`；`--accept-current` 以磁盘 refs 收口 |
| 回收站清理 | `hub-admin repository purge [--retention-days N]` | 停服后删除超期软删除行与 `trash/<id>.git`，默认保留 30 天 |
| CLI（管理运维） | `hub-cli auth/health/user/team/grant/service-account` | 登录/登出/健康检查/账号/团队/授权，以及 service account 与 Agent token 管理，全部走 HTTP |
| CLI（浏览查询） | `hub-cli project/repo/attachment/...` | 工程、仓库、refs/commits/tree/blob/diff、`repo refs create/delete`、`repo knowledge tree|page|search|status`、`attachment upload/get/download/delete`；共享 runtime 与 repository 命令已独立编译；`--json` 输出原始响应 |
| CLI（发布/部署） | `hub-cli release/environment/deployment` | `release publish/list/get`（从同仓库 succeeded build Job 发布）；`environment create/list/get/update/delete`；`deployment create/get/list/cancel/rollback/reconcile`；环境/部署写操作复用隐式 ETag + `--version` CAS，全部走 OpenAPI |
| CLI（代码操作） | `hub-cli git clone/fetch/push` | 调官方 git；凭据只进子进程 argv，clone 后 `origin` 不含令牌 |

仓库 JSON 含 `clone_url`（相对路径 `/git/<uuid>.git`）。Git 认证的用户名被忽略，password 必须是有效会话令牌或未撤销、未过期的 Agent token。

## 3. 明确未实现（不要假装可用）

- `uncertain`/`reconciling` 的在线解冻入口（只有离线 `hub-admin repository reconcile`，没有管理端点）。
- 分支/标签的受控合并没有独立端点；`POST|DELETE /api/v1/repositories/{id}/refs` 与 CLI `repo refs create/delete` 已实现；`CommitChanges` 已实现（见第 2 节）。
- Git LFS、SHA-256 仓库、多实例/多主写入。
- 附件只做了本地对象目录：没有跨仓库去重、Range/断点续传、签名直传、未引用扫描与 `kind=artifact` 制品；ready 附件分页已实现，上传下载整体缓冲，不是流式。文件读写仍只经由 `commits`/`tree`/`blobs`。
- 知识库的异步 `202 + job_id` reindex（已提供同步幂等 `POST .../knowledge/reindex`）、重定向表、向量/语义检索、PDF/OCR、全仓代码搜索；跨仓库搜索已实现为按可读仓库 ACL 过滤的 FTS5/LIKE 全局接口。
- Issue、PR、人工/自动/AI 评审（用户已要求暂缓）。
- Agent 的附件删除/账号与平台管理、Agent 专用 MCP；Agent 维护环境/发布/部署（环境/发布/部署写操作人类专用，Agent 403）；部署 unknown 后自动重试/自动对账、多 Runner 调度、容器编排、定时触发。
- Agent 之外的通用 PAT/scope、token 轮换、SSO/LDAP。
- CORS、前端、备份/恢复工具；审计暂无保留期清理，日志暂无轮转，指标暂无持久存储/远端推送与告警规则。
- 幂等键与异步 job（当前所有创建/推送都是同步）。

## 4. 架构与代码地图

分层：`Transport → Application → Identity/Project/Repository → Platform`，`contracts` 为纯头文件 DTO/异常。

```text
CMakeLists.txt
api/openapi.json                 # 62 paths / 83 operations / API 0.8.0
apps/
  admin_main.cpp                 # hub-admin
  hook_main.cpp                  # hub-hook（pre/post-receive）
  server_main.cpp                # hub-server（定位同目录 hub-hook）
  runner_main.cpp                # hub-runner：claim、源码快照、argv 步骤、日志与制品上传
  cli_main.cpp                   # hub-cli 主入口（只链接 Drogon，不链接 hub_core）
src/
  contracts/{error,models}.hpp
  platform/database.{hpp,cpp}    # SQLite/WAL/迁移/outbox + 同事务独立审计
  platform/database_audit.cpp    # 审计 INSERT 与稳定快照分页
  platform/observability.{hpp,cpp} # 请求上下文、JSON Lines、内存 Prometheus
  platform/crypto.{hpp,cpp}      # UUID/token/scrypt/时间
  platform/instance_lock.{hpp,cpp}
  platform/process.{hpp,cpp}     # 无 shell 子进程
  identity_access/store.{hpp,cpp}
  identity_access/agent_store.cpp # service account、Agent token、scope 与资源限制
  project/store.{hpp,cpp}
  repository/store.{hpp,cpp}     # repository_* / git_* 表
  repository/git.{hpp,cpp}       # GitService 基础设施、路径和进程辅助
  repository/git_lifecycle.cpp   # bare 仓库生命周期与回收站
  repository/git_recovery.cpp    # Git 操作复核、恢复与 reconciling
  repository/git_http.cpp        # git-http-backend CGI 桥
  repository/git_history.cpp     # refs/提交/tree/blob/diff 只读查询
  repository/git_refs.cpp        # ref 解析、创建、删除与默认分支
  repository/git_mutation.cpp    # 批量文件提交与 update-ref CAS
  repository/git_detail.hpp      # GitService 拆分单元共享的私有实现契约
  automation/store.{hpp,cpp}     # runner、job、attempt、lease/fencing、日志与制品元数据
  knowledge/index.{hpp,cpp}     # 知识目录遍历、索引重建、trigram/LIKE 检索
  attachment/object_store.{hpp,cpp} # 对象 key、SHA-256、临时文件、原子发布与清理
  attachment/store.{hpp,cpp}     # file_attachments 元数据
  app/application.{hpp,cpp}      # 组合根、公共校验、启动恢复、就绪检查
  app/application_identity.cpp   # 账号、会话、团队、授权
  app/application_project.cpp    # 工程与能力
  app/application_repository.cpp # 仓库生命周期
  app/application_git.cpp        # Git、历史、refs、文件提交
  app/application_knowledge.cpp  # 知识库门面
  app/application_attachment.cpp # 附件
  app/application_audit.cpp      # 管理员查询与请求拒绝审计
  app/application_agent.cpp      # Principal、service account、Agent token、scope 与受限仓库写入
  app/application_jobs.cpp       # runner 管理、Job 创建/查询/取消、claim/lease/fencing、制品
  app/application_internal.hpp   # Application 拆分单元共享的私有实现契约
  transport/server.{hpp,cpp}     # REST 路由、请求校验与 multipart 逻辑
  transport/server_common.cpp    # JSON/错误响应封套
  transport/server_runtime.cpp   # 工作池、监听器与优雅退出
  transport/server_auth.cpp      # 登录、会话、当前用户路由
  transport/server_identity.cpp  # 用户、团队、成员路由
  transport/server_agent.cpp     # service account 与 Agent token 管理路由
  transport/server_jobs.cpp      # Job、runner claim/attempt 与制品路由
  transport/server_project.cpp   # 工程、授权路由
  transport/server_attachment.cpp # 附件与 multipart 路由
  transport/server_repository.cpp # 仓库、refs、提交、知识库路由
  transport/server_git.{hpp,cpp} # Git Smart HTTP 与 Basic 认证适配
  transport/server_json.{hpp,cpp} # JSON 响应序列化
apps/
  cli_main.cpp                  # CLI 主编排与命令分派
  cli/{cli_runtime,cli_error,cli_config,cli_output,cli_payload,git_process}.{hpp,cpp} # CLI 共享运行时、错误、配置、输出、payload 与 Git 子进程
  cli/commands/{auth,identity,project,repository,git,agent}.cpp # CLI 命令组独立编译单元
tests/core_tests.cpp             # 核心测试入口（含 TestObservability）
tests/core_test_support.{hpp,cpp}# 核心测试公共夹具与辅助函数
tests/core_*_tests.cpp           # 各领域核心测试实现（含 core_job_tests.cpp）
tests/http_e2e.py                # HTTP E2E 入口与测试类组装
tests/http_suite/*.py            # HTTP 各领域用例（含 jobs.py 与真实 hub-runner）、夹具、客户端和 schema 校验
tests/cli_e2e.py                 # CLI E2E 入口与用例
docs/00-13                       # 设计、边界与路线（14 是决策记录 ADR）
docs/14-系统架构实施说明.md       # 实施决策记录：为什么这样选
docs/15-接口实施契约.md           # 已实现不变量 + 未实现草案
docs/specs/                      # 切片规格与任务（cli/knowledge/attachments）
docs/wiki/01-16                  # 当前实现说明（13 Git，14 CLI，15 知识库，16 附件）
HANDOFF.md                       # 本文件
```

`application.cpp`、`git.cpp`、`core_tests.cpp` 和 `http_e2e.py` 都是组合/入口或共享基础文件，不应被理解为各自领域的全部实现；修改具体功能前应按领域查找同目录的 `application_*.cpp`、`git_*.cpp`、`core_*_tests.cpp` 或 `http_suite/*.py`。

CMake 目标：`hub_core`（静态库）、`hub-admin`、`hub-hook`、`hub-server`（需 Drogon）、`hub-cli`（需 Drogon，不链接 `hub_core`）、`hub-core-tests`。CTest：`hub-core`、`hub-http`、`hub-cli`。

数据目录（启动时会规范为绝对路径）：

```text
<data>/
  .hub.lock
  db/hub.db
  repositories/<uuid>.git/        # bare 仓库 + hooks
  objects/<k0k1>/<k2k3>/<key>     # 附件对象
  objects/.tmp/                   # 上传临时文件，启动清理
  artifacts/<job_id>/<artifact_id> # hub-runner 上传的构建制品
```

关键表：

- `iam_*`：用户、会话、团队、成员、工程授权；`iam_service_accounts`、`iam_agent_tokens` 与 scope/资源限制表。
- `job_runners` / `job_jobs` / `job_attempts`：runner 凭据摘要、固定 commit 的 Job、attempt/lease/fencing。
- `job_logs` / `job_artifacts`：日志段与制品元数据；制品正文在 `data/artifacts/<job_id>/<artifact_id>`。
- `project_projects`。
- `repository_repositories`：UUID、project、slug、default_branch、state、version、created_by。
- `git_operations` / `git_operation_refs`：prepared/confirmed/rejected/uncertain 与逐 ref old/new OID。
- `kb_index_state` / `kb_documents` / `kb_search`（FTS5 trigram）：知识库派生索引，可整仓重建；`kb_search` 无外键，purge 时显式清理。
- `file_attachments`：附件元数据（ready/deleted、object_key、sha256、版本、删除时间）。
- `outbox_events`：Project/User/Team/Membership/Grant/Repository 事件，无投递器。

## 5. 关键设计决策（为什么这样写）

| 决策 | 内容 | 原因/代价 |
|---|---|---|
| Git 实现 | 官方 `git` + `git-http-backend` | 不重写 pack/Smart HTTP；服务机必须安装 Git |
| 仓库创建 | 同步：staging `git init --bare` → DB provisioning → 原子 rename → DB ready | 没有任务系统，不能返回伪 202/job |
| 发布版本 | `provisioning→ready` 不推进 version | 新仓库首次响应固定 ETag `"v1"` |
| Git 认证 | HTTP Basic，password=8 小时会话令牌，username 忽略 | 不新增 PAT；令牌会出现在 URL 中，私网可接受 |
| 推送串行 | 每仓库进程内 mutex（写路径） | 单实例 + 实例锁；多实例需重做 |
| 权限重检 | `hub-hook` 独立进程直接打开同一 SQLite | 避免在 receive-pack 环境复用 Application/实例锁；用短事务 + 5s busy timeout |
| 结果核对 | post-receive 确认；子进程退出后按实际 refs 复核；混合→uncertain+reconciling | 不出现“DB 说没成、磁盘说成了” |
| 默认分支 | 禁删除、禁 non-FF（对所有人） | tag/非分支需 `repository.refs.manage` |
| 改名/默认分支变更 | 同一 `PATCH`；分支变更先校验磁盘 ref 存在并同步 `HEAD`，DB 失败回滚 HEAD | 默认分支不能指向不存在的 ref |
| 归档 | `state=archived` 只读：读路径不变，push 与分支变更拒绝 | 不改磁盘布局；恢复只改状态与版本 |
| 删除 | 软删除：目录 rename 到 `trash/<id>.git` + `deleted_at`，立即 404 | 单人维护，不做不可恢复的物理删除；清理由离线 purge 执行 |
| 请求限额 | JSON 1 MiB；Git/附件/传输 128 MiB；附件单文件 100 MiB；CGI 输出 256 MiB | pack 与附件需要；目前整体缓冲在内存 |
| 附件存储 | 本地对象目录 + `file_attachments` 元数据；先 rename 再插行 | 不引入 S3/MinIO；插行失败删对象；无去重 |
| 附件删除 | 软删除保留 7 天，启动时清理行与对象；仓库 purge 先删对象再删行 | 单人维护，不做后台任务与下载租约 |
| 并发模型 | Drogon 2 I/O + JSON 池 4/128 + Git 池 2/16 | 长推送不占满 JSON 队列 |
| 工作池满载 | 429 `CAPACITY_LIMIT` | 有界、不无界建线程；`/health/live` 在框架线程直接应答，不受队列影响 |
| 解冻 `reconciling` | 离线 `hub-admin repository reconcile [--accept-current]`，占实例锁 | 解冻是人工决策，必须独占数据目录；不新增在线“改写真相”接口 |
| 关闭顺序 | SIGTERM/SIGINT 先 drain 两个工作池，再 `quit()` 事件循环 | 让在途响应有机会送达；drain 期间新请求返回 429 |

角色 capability：

| 角色 | actions |
|---|---|
| Owner | project.read/manage/members.manage + repository.read/write/create/refs.manage |
| Maintainer | project.read + repository.read/write/refs.manage |
| Developer | project.read + repository.read/write |
| Reporter/Viewer | project.read + repository.read |
| 管理员 | 全部 |

## 6. 构建、测试与运行

Linux/WSL（本项目已用 WSL Ubuntu 22.04 / GCC 11.4 / CMake 3.22.1 验证）：

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
```

Release 与 ASAN：

```sh
cmake --preset linux-release && cmake --build --preset linux-release
ctest --preset linux-release --output-on-failure
cmake -S . -B out/build/core-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer"
cmake --build out/build/core-asan -j 4
ctest --test-dir out/build/core-asan -R hub-core --output-on-failure
```

手工运行：

```sh
printf '%s\n' 'Local-test-password-2026' | \
  out/build/linux-debug/hub-admin init --data-dir ./data --username admin --password-stdin
out/build/linux-debug/hub-server --data-dir ./data --host 127.0.0.1 --port 8080
printf '%s\n' 'Local-test-password-2026' | \
  out/build/linux-debug/hub-cli auth login --server http://127.0.0.1:8080 \
    --username admin --password-stdin
out/build/linux-debug/hub-cli repo create --project <project-id> --slug demo --name 演示仓库
out/build/linux-debug/hub-cli git clone <repository-id> --dir ./demo
```

前提：

- `git` 必须在服务进程 PATH 中，且提供 `git-http-backend`。
- `hub-hook` 必须与 `hub-server` 同目录（server 只查自身目录，Windows 也尝试 `.exe`）。
- 测试需要 Python 3；`hub-http` 与 `hub-cli` 都会启动真实 server 并调用真实 git CLI。
- `hub-cli` 登录后凭据在 `~/.config/hub/config.json`（POSIX `0600`）；可用 `HUB_URL`/`HUB_TOKEN`/`--token` 临时覆盖。
- WSL 中若继承无效 TMP/TEMP，直接跑二进制会报 `temp_directory_path`；用 CTest（已为测试设置 TMPDIR/TMP/TEMP）。
- 工具包装器有时在成功命令后追加 `.../claude-...-cwd: No such file` 并以 1 退出；以 CMake/CTest 自身输出判断结果。

创建一个仓库并真实 clone：

```sh
curl -s -X POST "http://127.0.0.1:8080/api/v1/projects/<project-id>/repositories" \
  -H "Authorization: Bearer $token" -H "Content-Type: application/json" \
  -d '{"slug":"demo","name":"演示仓库"}'
git clone "http://hub:$token@127.0.0.1:8080/git/<repository-id>.git"
```

## 7. 已验证结论（2026-12-07）

- Linux Debug：完整 CTest 6/6 通过（`hub-core`、`hub-process`、`hub-runner-lifecycle`、`hub-http`、`hub-cli`、当前构建启用的 `hub-performance`）；`hub-http` 当前 25 个用例，`hub-cli` 12 个用例。
- Linux Debug 本轮耗时：`hub-core` 93.96 秒、`hub-process` 1.75 秒、`hub-runner-lifecycle` 25.34 秒、`hub-http` 161.26 秒、`hub-cli` 37.11 秒、`hub-performance` 32.58 秒，总计 352.09 秒。
- 本轮覆盖 schema 11、Agent 受限仓库写入、跨仓库知识库搜索、Runner platform/labels 定向路由、draining/disabled、并发 claim、Windows 跨平台进程/路径代码与 Hook 输入校验。
- Linux Release、ASAN/UBSAN 与 Windows/MSVC 原生构建/运行需分别独立验收；本轮未把 Linux 结果外推为 Windows 已验证。
- CLI E2E 覆盖：帮助/用法退出码、登录与配置 `0600`、登出、健康检查、工程与仓库生命周期（含隐式 `ETag` 与过期 `--version` 409）、账号/团队/授权、真实推送后的 refs/commits/commit/tree/blob/diff、`repo refs create/delete`（`--json` 过 schema 校验、CAS 冲突）、退出码矩阵、clone/push/fetch 闭环与 `origin` 去凭据、凭据优先级。
- HTTP 用例覆盖：健康/身份、授权隔离、ETag/CAS、并发、分页、非法输入、大小上限、重启、多字节密码、账号生命周期、团队角色与 LAST_OWNER、Git 托管闭环、同仓库并发 push、只读历史浏览、知识库全局搜索、附件、审计/指标、Agent、Job 与 Runner 路由。
- Git E2E 覆盖：空仓库 clone、3 MiB pack 首次 push、第二客户端 clone/fetch、Developer push、Viewer 只读、撤权拒绝、默认分支强推/删除拒绝、重启后 clone/push、两客户端并发 push 不同分支（refs 不丢、仓库仍 ready）。
- 核心测试覆盖：并发 Owner 删除、仓库生命周期（创建/改名/归档/恢复/删除/清理）、分支/标签 refs 写入（创建/删除/CAS/权限/默认分支保护/git_operations confirmed）、Git 操作恢复（confirmed/uncertain/reconciling）、解冻闭环（默认仍冻结 / `accept-current` 收口 / 幂等）、中断 push 的两种可解释结局、只读历史（refs/commits 分页/commit 统计与重命名/tree/blob/diff/权限与空仓库）、知识库（空态、提交与 CAS、单仓库与跨仓库 FTS5/LIKE、中文 trigram 与单字 LIKE、rename/delete、历史 OID、门面约束、Viewer 只读、purge 清理）、附件、Agent token/write、Job/Runner claim/fencing/routing、v1→v11 迁移。
- 附件 E2E 覆盖：真实 multipart（中文文件名 + 二进制正文）、下载逐字节一致与 `filename*`、Range 被忽略、415/400/428/409/404、仓库删除后元数据/下载/上传 404；CLI 上传/读取/下载/删除与退出码。
- 知识库 E2E 覆盖：真实 push 后 tree/page/index-status/search；中文三字与二字、ASCII、空结果；`q`/`limit`/未知参数/path/ref+oid 的 400 与缺失 ref 409；`knowledge/commits` 201 + `Location` 与索引推进、陈旧 head 409、目录外 400、通用 `commits` 201、text+base64 同给 400、缺 `expected_head_oid` 400、bob 404、归档后写入 409。
- 只读历史 E2E 覆盖：真实 push 后 refs、commits（limit/offset）、commit 详情、根与子目录 tree、blob base64 解码、diff patch；缺失 ref 409、非法 ref/path/oid/未知参数 400、无授权 404、归档可读、删除后 404。
- 生命周期 E2E 覆盖：PATCH 的 ETag/428/409/400 与越权 404；默认分支必须先存在；归档后 clone 成功、push 被拒、分支变更 409；恢复后 push 成功；删除 204 后详情/列表/Git 全 404，目录位于 `trash/`。
- 额外手测：相对 `--data-dir data` 下 clone/push 成功（数据目录已规范为绝对路径）；`hub-admin repository reconcile` 在服务运行时返回 `INSTANCE_IN_USE`，停服后 `exit 3 → --accept-current → exit 0` 且随后可继续 push；SIGTERM 下 server 退出码 0。
- **未验证**：Windows/MSVC、Git for Windows hook、真实 push 中途强杀进程、高并发压测、>128 MiB pack。

## 8. 已知风险与坑

| 项 | 现状/影响 | 建议 |
|---|---|---|
| Windows | 代码有 `CreateProcessW`/UTF-16 路径，但未编译/运行；Git for Windows 通过自带 sh 执行 hook 未验证 | 优先加 Windows CI；确认 hub-hook.exe 同目录、路径含空格、hook 换行 |
| `reconciling` 解冻需停服 | 已有离线命令与测试；服务运行中会拒绝执行 | 若停机不可接受，再加管理端点并与仓库互斥协调 |
| 大仓库/大 push | 请求体与 CGI 输出整体驻留内存；128 MiB 上限 | 流式管道、配额、监控；或前置反向代理 |
| 令牌在 URL | clone URL 可能进 shell 历史/日志；`hub-cli` 把带凭据 URL 放在 git 子进程 argv 中 | 私网可接受；跨机器建议 TLS + 凭据管理器 |
| 日志/指标/审计保留 | 已有最小闭环；无内置轮转、持久指标与审计保留期 | 外部采集 stderr/hooks.jsonl、Prometheus 抓取；保持禁敏感数据与低基数标签 |
| outbox 无消费者 | 事件只落库 | 后续活动/索引/通知按 outbox 位点消费 |
| 工程列表 N+1 | 全表扫描 + 逐工程查权限 | 授权过滤下推 SQL、`LIMIT limit+1` |
| 单实例 | 实例锁阻止第二个 server；内存 mutex 依赖此假设 | 多实例前先改为数据库/文件锁 |
| 迁移框架 | 手写 1→2→…→11；无 down | 新版本只追加，必须用旧库真实数据测试 |
| OpenAPI 校验器只覆盖声明内请求 | Git 路由不参与 JSON schema 校验 | 修改 Git 行为时补真实 git E2E |
| 本环境 Bash heredoc 会展开反引号与 `$` | 曾导致 OpenAPI `$ref` 被清空 | 多行脚本先用 Write 写文件再执行；生成后校验 JSON 键 |
| 测试用真实进程/真实 Git | 依赖服务机工具链 | CI 固定 git 版本；失败时先看 server.log |

## 9. 建议的后续规划

用户优先级未完全排定，以下为建议顺序；开始前先和用户确认下一片范围。

### A. 收尾 Git 托管（P0/P1）

1. **恢复闭环**：已有离线解冻命令与中断/混合结果测试；剩余为真实 push 中途强杀进程的崩溃注入，以及可选的在线管理端点。
2. **仓库生命周期补全（已完成）**：改名/默认分支变更/归档/恢复/删除/离线 purge 已实现并有 core + HTTP 测试；剩余为 `trash/` 的自动定时清理（当前只有离线命令）。
3. **分支/标签与历史 API（部分完成）**：`GET refs`、`commits`、`commits/{oid}`、`tree`、`blobs/{oid}`、`diff` 复用官方 Git 输出；`POST|DELETE refs` 已提供分支/标签创建与 CAS 删除；剩 `refs/notes`、blame、受控合并、搜索等扩展。
4. **CLI（部分完成）**：`hub-cli` 覆盖管理运维、浏览查询、`repo refs create/delete`、发布/环境/部署与 clone/fetch/push；剩自动翻页与 shell 补全。
5. **推送策略**：分支保护规则从“仅默认分支硬编码”扩展为可配置；tag 规则；可选强制推送权限。
6. **Windows 支持**：MSVC 构建、Git for Windows、hook 路径/编码、CI（含 `hub-cli` 的 `CreateProcessW` 路径）。

验收建议：多客户端并发 push、断点/超时、重启恢复、归档后所有入口拒绝写、删除后磁盘与 DB 一致、大 pack 流式。

### B. 文件与知识库（附件基础切片已完成）

- 已实现：`POST .../commits` 批量文件提交（单提交 + ref CAS）、`.../knowledge/*` 四个只读端点与知识门面、FTS5 trigram 索引在 push/提交后同步重建、知识目录与扩展名可配置。
- 已实现附件本地上传/读取/下载/软删除（schema 6，`data/objects/`，7 天保留窗口，仓库 purge 联动）。
- 仍未实现：附件未引用扫描、跨仓库去重、Range/断点续传、签名直传、制品 `kind=artifact`、异步任务系统、重定向表、向量/语义检索、全仓代码搜索、索引增量 diff。跨仓库知识库字面检索已实现，当前仍没有向量/语义搜索。
- 同步 `POST .../knowledge/reindex`、默认分支切换自动重建与“旧 OID 不覆盖新 OID”保护已实现。

### C. Agent 访问（当前受限读写已完成）

- 已实现服务账号与受限令牌（scope、资源范围）及 REST/Git 受限仓库写入；Agent 必须走与人类相同的权限判定与 Git 准入，不能有旁路。
- 仍未实现通用 PAT、token 轮换、Agent 附件删除/平台管理、Agent 专用 MCP。

### D. 多人协作 / PR（用户已暂缓）

- 不要主动实现。恢复时先确认评审是人工还是自动；当前只有 Git 分支与 outbox 基础。

### E. 工程快速部署（P3）

- 这是用户明确要求的业务功能：固定 commit → Runner 构建 → 制品 → 发布/启动/健康检查/回滚。
- 平台安装成功不算快速部署；需要真实测试环境验收。
- 需要任务/租约表与独立 `hub-runner`，Runner 不访问平台数据库。

## 10. 工作约定（务必遵守）

1. 真相源优先级：代码/测试 > `api/openapi.json` > Wiki > 设计文档。发现冲突先修文档或实现，不接受“两份都算对”。
2. 任何新路由/字段/错误码：同一变更更新 OpenAPI、`docs/15`、Wiki 09（Git 相关同时更新 13）与测试。
3. 任何表/迁移：更新 Wiki 04、10，并用旧版本真实数据做迁移测试；禁止修改已发布迁移 DDL。
4. 业务校验放 Application，传输层只做形状；SQL 只出现在拥有该表的 Store，全部参数绑定。
5. 不注册假路由、不返回伪成功；未实现能力保持 404 并在文档标注。
6. 不在持有 `Database` 锁时做子进程/网络等待；Git 子进程在锁外执行。
7. 外部命令使用 `platform::RunProcess` 的参数数组，不拼 shell；hook 失败必须非零退出。
8. 敏感信息（密码、令牌、摘要、请求体）不得进入日志或错误消息。
9. 测试使用真实 SQLite/HTTP/Git；并发断言看计数，不依赖线程顺序；只断言稳定 code/status。
10. 多行脚本用 Write 工具写成文件再执行（本环境 heredoc 会展开反引号与 `$`）。
11. 不创建 git 提交、不安装全局软件、不改用户预设，除非用户明确要求。
12. 修改后至少跑 Linux Debug 全套；影响核心时再跑 Release 与 ASAN；Windows 未跑就明确写“未实测”。

## 11. 关键文件速查

| 想知道 | 看 |
|---|---|
| 路由、限额、Basic 认证、工作池 | `src/transport/server.cpp` |
| 用例、权限、事务、启动恢复 | `src/app/application.cpp` |
| 角色到 action、LAST_OWNER/LAST_ADMIN | `src/identity_access/store.cpp`、`src/app/application.cpp` |
| 仓库两阶段创建、CGI、rescue | `src/repository/git.cpp` |
| 推送准入与确认 | `apps/hook_main.cpp` |
| 表结构/迁移 | `src/platform/database.cpp` |
| 子进程语义 | `src/platform/process.{hpp,cpp}` |
| 机器契约 | `api/openapi.json` |
| 当前实现说明 | `docs/wiki/`（Git 看 13） |
| 测试装置与用例 | `tests/core_tests.cpp`、`tests/http_e2e.py`、`tests/cli_e2e.py` |
| 设计与规划 | `docs/00-13` 与 `docs/15 §4`（注意状态标注） |
| 技术选择理由 | `docs/14` |

## 12. 接手后的第一轮自检

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug --output-on-failure
```

预期：`hub-core`、`hub-http`、`hub-cli` 均通过；HTTP 套件约 70 秒、CLI 套件约 40 秒（含真实 Git）。若失败：

1. 确认 `git --version` 可执行且 `git http-backend` 存在；
2. 确认构建目录里 `hub-hook` 与 `hub-server` 同级；
3. 用 CTest（不要直接跑二进制）以获得正确的 TMPDIR；
4. 查看测试临时目录下的 `server.log`。

## 13. 需要用户确认的未决问题

- 下一片：推送策略（可配置分支保护）、文件/知识库，还是 Windows 支持。
- Windows 是否是当前必须支持的交付平台（决定是否先投入 MSVC/CI）。
- 回收站保留窗口是否维持 30 天，以及是否需要定时清理（当前只有离线 `repository purge`）。
- Agent 访问的首选协议与客户端（REST、MCP）以及离线要求。
- `hub-cli` 是否需要更贴近 Git 的体验（自动翻页、shell 补全、受控合并命令）。
- 团队规模、仓库/附件典型大小、是否需要 LFS 或配额。
- PR/评审恢复的时间点与人工/自动边界。
