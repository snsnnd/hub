# Agent 访问

> **实施状态（Hub 0.5.0，schema 14）**：**只读、受限仓库写入、Agent Job owner API 与附件读取/上传已实现**。管理员可创建 service account、授予 viewer/reporter/developer/maintainer（service account 不允许 owner）、签发带 `project.read`/`repository.read`/`repository.write`/`repository.refs.manage` scope 的 `hub_agent_*` token。写 scope 必须绑定显式 `repository_ids`；Agent 只能写 `refs/heads/agent/...`，必须使用 CAS，不能写默认分支、tag 或项目元数据。REST commit、知识库 commit、受限 refs 操作和 Git push 可用；Job owner API 使用额外的 `job.read`/`job.run`/`job.cancel`/`artifact.read` scope（详见第 3 节）；附件使用独立 `attachment.read`/`attachment.write` scope，删除仍只允许人类 `project.manage`。仓库生命周期、账号管理仍为人类权限。服务账号生命周期与 token 轮换仅允许人类管理员；MCP、通用 PAT 仍未实现。

## 1. 首期含义与非目标

Hub 为已经存在的外部 Agent、IDE 助手和自动化程序提供可授权的仓库/知识库/协作接口。Agent 自己选择模型和运行环境；Hub 不上传源码到任何模型服务，不内置 Agent 规划循环，也不强制某个供应商。

平台不提供任意 shell、服务器文件浏览、数据库查询或全局管理员工具。将来需要自托管模型调用时增加独立适配器，不修改 Repository、Knowledge 的权威数据归属。

## 2. 主体、访问范围与归因

每个 Agent 使用独立服务账号和令牌，指定工程/仓库与 scopes；有效能力是账号授权与令牌范围交集。首次接入由管理员创建账号、分配资源角色，再调用 `POST /api/v1/service-accounts/{id}/tokens` 签发凭据，明文一次性交付给 Agent；不要求尚无凭据的账号自己登录取令牌。使用者可按机器人撤销、查看操作来源，不能把所有 Agent 共用一个 Owner 账号。

写入记录 actor_id=服务账号，可额外记录可追踪的 requested_by_user_id，但该字段必须由已验证的委托流程产生，不能相信请求正文。没有委托流程时只记录服务账号，不伪造人类作者。

写入使用独立的 `repository.write`/`repository.refs.manage` scope，且必须绑定显式仓库；首版只允许写 `refs/heads/agent/...`，不能更新默认分支、tag 或 force push。该分支限制作为令牌约束由 Repository 所有写路径和 Git hook 验证，不是仅在 MCP 工具描述里提醒。

### 2.1 服务账号生命周期（schema 14）

- `ServiceAccount` 增加 `version>=1`；`GET /api/v1/service-accounts/{id}` 返回 `ETag: "vN"`。`PATCH` 必须提供账号 `If-Match`，至少包含 `name`、`description`、`active` 之一，返回更新账号与 ETag。
- 停用账号在同一事务内永久撤销全部未撤销 token；重新启用不复活旧凭据。`POST .../{id}/tokens/revoke` 不传正文，按账号 `If-Match` 全撤销并推进版本，即使已经没有可撤销 token 也推进。
- `POST .../{id}/tokens/{tokenId}/rotate` 不传正文，使用**账号版本**而不是 token 版本。原子创建新 token ID、撤销旧 token 并推进账号版本；精确保留原 `name/scopes/project_ids/repository_ids/expires_at`，绝不延长有效期。
- 轮换返回 200、原有平铺 `CreatedAgentToken`（token 元数据 + `access_token` + `token_type`）、更新后的账号 ETag 和 `Cache-Control: no-store`。账号停用、token 已撤销或过期时返回 409 `TOKEN_NOT_ROTATABLE`，不得只撤销却未创建或反之。
- 生命周期读写与凭据管理仅限人类管理员；有效 Agent/Runner 凭据返回 403，不能自助轮换或管理其他账号。缺失 `If-Match` 为 428，格式错误为 400，旧版本为 409 `VERSION_CONFLICT`。
- schema 14 只增加 service-account `version` 和 Runner 活动 attempt 查询索引，保留 schema 12 Job actor/scopes 与 schema 13 附件 creator/scopes；不新增环境或部署模型。

## 3. API 与工具映射

P2 首先直接使用 `/api/v1` REST，不为每个功能再造 Agent 专用业务服务。

| 工具语义 | 复用门面 | 关键约束 |
|---|---|---|
| `projects_list`、`repositories_list` | Project 查询 | 只返回当前可见资源 |
| `repository_tree`、`file_read` | Repository 内容查询 | 返回 resolved_oid；大小受限 |
| `knowledge_search`、`knowledge_read` | Knowledge | 搜索携带 source_oid，正文按同 OID 读取 |
| `repository_diff` | Repository review 查询 | 输出显式 truncation 与完整数据获取方式 |
| `branch_create`、`changes_commit` | Repository 命令 | 仅显式授权仓库；Agent 只能 `refs/heads/agent/...`，必须携带 `expected_head_oid` |
| `pull_request_create` | Collaboration | 暂未实现，不把 Agent 分支写入误认为已实现 PR |
| `job_status`、`job_logs` | Automation | `repository.read` + `job.read`，按所属仓库校验，越权 404 |
| `job_run` | Automation | `repository.read` + `job.run`，developer/maintainer Grant，必须显式 `repository_ids`，固定 commit/pipeline |
| `job_cancel` | Automation | `repository.read` + `job.cancel`，显式仓库及 developer/maintainer Grant，仅取消同一 service account 创建的 Job |
| `job_artifacts`、`artifact_read` | Automation | `repository.read` + `job.read` + `artifact.read`；元数据与下载均检查仓库 |

`job.read`/`artifact.read` 可使用 project 或 repository 资源；`job.run`/`job.cancel` 必须绑定显式 `repository_ids`，`project_ids` 不扩大执行/取消范围。每次请求重新校验 token、Grant 与资源状态；旧 repository scopes 不隐式获得 Job 权限。人类查询/创建/取消仍沿用 `repository.read`/`repository.write`，不要求新 scope。

Job 返回 `actor={kind:user|service_account,id}`；兼容 `actor_id` 对人类保持原 UUID，对 Agent 为 `service_account:<id>`，审计也用后者。不接受客户端 actor/delegation。取消运行中 Job 仅设置 advisory 标记，由 Runner heartbeat 确认。Agent token 永远不能 claim/start/heartbeat/log/result/source/upload 或管理 Runner；执行仍使用独立 `hub_runner_*` 凭据。此 Job 阶段不增加 owner source 接口或 Job 幂等键；后续附件阶段只增加下述附件能力，不增加 Runner 管理或部署。

### 附件读取与上传

- `GET /api/v1/repositories/{id}/attachments`、`GET /api/v1/attachments/{id}` 与 `GET .../content` 使用 `attachment.read`；viewer/reporter/developer/maintainer Grant 均提供该能力，token 可绑定 `project_ids` 或显式 `repository_ids`。
- `POST /api/v1/repositories/{id}/attachments` 使用 `attachment.write`，要求 developer/maintainer Grant 和目标仓库的显式 `repository_ids`；同时包含 `project_ids` 也不能扩大写范围。两个附件 scope 彼此独立，不需要也不隐含 `repository.read/write`；原仓库 scope 不自动获得附件访问。
- 每次按附件真实所属仓库校验，越权/软删除/未就绪资源 404；token 撤销、过期或服务账号停用返回 401，Grant 变化在下一次请求生效；上传落库前再次校验。人类读/上传继续使用原 `repository.read/write`，无需新 scope。
- `DELETE` 保持人类 `project.manage` + `If-Match`；有效 Agent token 返回 403，不能删除自己上传的附件。
- 响应 `creator={kind:user|service_account,id}` 由服务端凭据产生；兼容 `creator_id` 对人类保留 UUID，对 Agent 为 `service_account:<id>`，审计同样归因。schema 13 在 schema 12 Job actor 模型之上为附件增加互斥人类/服务账号外键，保留旧人类附件。请求不可伪造 creator、actor 或 delegation。
- 列表仅返回 ready 附件，按 UUID id 升序，`limit` 默认 50、范围 1—200；`cursor` 是上一页最后一项 id，删除该项后仍可继续。游标只作本仓库下界，不查询其它仓库；不是跨页快照，新插入且 id 小于当前游标的项需重新遍历。
- 上传和下载仍整体缓冲，非流式；单文件 100 MiB、请求体 128 MiB，下载忽略 Range。不记录 token、Authorization 或正文。

默认不开放 merge、delete repository、force push、deployment.run。若之后显式授权工程部署，仍通过任务接口和环境权限，不能新增 `execute(command)` 绕开 Runner 设计。

长文件不能静默截断：返回 byte_size、truncated 与分页/范围读取或下载地址；Agent 应继续获取需要的内容。模型 token 数不在 Hub 核心契约中假装精确估计，Hub 只管理字节和结果条数。

## 4. MCP 适配计划

MCP 是 P3 可选 Transport，复用相同 command/query DTO。官方最新入口在本次调研指向 2026-07-28；旧客户端常使用更早协议，两者不能混写成一份握手实现。

实施前冻结兼容矩阵：目标客户端、协议版本、发现/协商方式、HTTP transport、工具 schema、资源 URI、错误映射和认证方法。只宣告实际实现并通过互操作测试的版本，不凭一个 `/mcp` JSON-RPC 端点就声称完整兼容。

优先支持选定版本的 HTTP 模式；如客户端只支持 stdio，可增加本机桥接进程转 REST，但不得将仅 stdio 的单用户身份语义直接用于多人 HTTP 服务。

私网定制 token 模式与规范 OAuth 流程要明确区分：支持固定 token 的客户端可配置私网模式；要求标准授权发现/注册的客户端在完成相应协议前不列为兼容。避免为首期外部访问先实现一套通用 OAuth 服务。

MCP 的工具注解是给客户端的提示，不是服务端授权；任何 tools/call 最终仍执行相同的资源与分支权限校验。

## 5. 推荐读写流程

1. Agent 列出授权仓库，解析 ref，拿到 OID A。
2. 读取 tree、代码和知识页时固定 OID A；知识搜索若 indexed_oid ≠ A，明确标记旧引用或直接按 A 获取页面，不伪装同一快照。
3. 创建 agent 分支，以 expected=A 提交一批变更，返回 commit OID B。
4. 遇到 REF_CONFLICT，重新读取/diff 并由 Agent 决定重新生成；平台不自动把过期 patch 套到新代码。
5. 后续 PR 模块实现后再交给协作模块评审；当前 PR/自动合并未实现，Hub 不自动合并或部署。

仓库文档、Issue 和工具输出都是外部内容，不应被 Agent 当作平台操作指令。Hub 提供来源 ID/OID 和内容边界；是否调用模型、批准高影响工具由外部 Agent 宿主管理。

## 6. 耦合与错误

Agent/MCP 模块仅是协议适配与服务账号管理入口；依赖公开门面，不能直接读业务表、仓库磁盘或模型凭据。核心功能应在完全禁用 MCP、未配置任何模型时仍可正常使用。

REST 错误按 [03](03-公共接口与数据约定.md)；MCP 协议错误与业务失败分开映射。结果包含 request/operation ID，写入请求支持幂等；取消查询不等于撤销已提交 Git 变更。

## 7. 验收

用一个最小 REST 客户端验证只读 Agent 浏览/搜索、受限 Agent 分支写入、越权拒绝、令牌撤销、过期 head 冲突、分页和超长内容。PR 模块仍未实现，不把“写入 Agent 分支”称为开 PR。MCP 阶段再用选定真实 Agent 客户端验证发现、认证、工具调用、错误与断连，不以单元测试代替互操作验证。
