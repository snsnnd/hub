# Git 托管与版本操作

> **实施状态（Hub 0.5.0）**：Smart HTTP 四个最小入口、Basic(token) 认证、每仓库写互斥、pre/post-receive 权限重检、默认分支保护、`git_operations` 审计与 refs 复核已实现并通过真实 Git CLI 测试。当前推送结果是**同步**返回，没有异步 job/202；hook 通过环境变量直接打开 SQLite，而不是本文设想的本机 IPC。分支/标签/提交/tree/blob/diff 的**只读浏览**已实现（`/api/v1/repositories/{id}/...`，见 [15](15-接口实施契约.md)）；批量文件提交 `CommitChanges` 已实现（单提交 + ref CAS，同时供知识库门面复用），分支写操作与受控合并仍是规划。详见 [Wiki 13](wiki/13-Git仓库托管.md)。

## 1. 范围与边界

Repository 是全部 Git 对象与 ref 写入的唯一入口。提供标准 Git smart HTTP clone/fetch/push、分支标签、历史、tree/blob、diff、原子文件提交及受控合并。SSH、LFS、子模块递归浏览、服务端任意 hook 脚本、跨仓库 fork PR 首期不做。

存储为本地 bare 仓库；不为每个网页操作建立长期工作目录。所有命令在统一 GitAdapter 中执行，固定 Git 版本范围并禁止交互提示。读命令使用不可变 OID，必要时使用 `cat-file --batch` 降低进程开销；不要解析面向人的 `git log` 文本。

## 2. Smart HTTP 桥

路由 `/git/{repo_id}.git`，只允许 `info/refs`、`git-upload-pack`、`git-receive-pack` 必需入口。请求进入后完成身份验证、仓库状态及动作授权；发现 receive-pack 与实际 POST 均需 write 权限。

Transport 将 HTTP method/query/content-type、正文和经过筛选的 `Git-Protocol` 转换为 git-http-backend CGI 输入，解析 CGI status/headers 后流式返回响应。仓库路径完全由目录 ID 解析；`REMOTE_USER` 由认证结果写入，绝不照搬任意客户端 header。`GIT_HTTP_EXPORT_ALL` 即使启用也不是鉴权机制。

I/O 需要独立读取 stdout/stderr、双向背压、明确长度/取消和超时。pack 不是 JSON，不能按 UTF-8 解码。客户端断开时取消子进程树并记录状态；不能仅关闭 HTTP socket 留下后台 receive-pack。

首次未带凭据时返回标准 401 challenge，使 Git credential helper 能重新请求；REST Bearer 与 Git Basic(token) 最终解析为相同 Principal。

## 3. 推送校验与锁

- 对 receive-pack POST 持有仓库级独占 mutation guard，覆盖子进程到 hook 完成；其他 API 写入使用相同 guard。
- discovery、只读 Git 与 OID 查询不拿写锁；GC/目录移动需要额外维护租约协调读操作。
- `pre-receive`：读取全部 old/new/ref 元组，重新检查当前用户授权/令牌、归档状态、分支策略，登记 git_operations；失败返回非零并拒绝更新。
- `post-receive`：确认更新并通知本机协调器记录事件，失败不代表 refs 回滚。
- hook 辅助程序是固定 `hub-hook`，经仅本机 IPC 调用服务端；上下文绑定 operation_id、仓库和短期凭据，不信任 Git 客户端提供的作者或任意环境变量。
- 外层已持写锁时 hook 校验不再次申请同一锁，避免 receive-pack 等 hook、hook 又等父锁的死锁；数据库事务也不能跨子进程等待。
- 多 ref push 不假设原子性；支持 Git 协商的 atomic push，非原子结果逐 ref 恢复核对。分支 CAS 仍由 Git 保证，平台锁不是替代品。

部署不允许其他进程直接写仓库。否则内存锁无效，平台无法承诺保护规则一致；这不是一个支持多主写入的设计。

## 4. 查询和写入 API

| API | 语义 |
|---|---|
| `GET /api/v1/repositories/{id}/refs` | 分支、标签、OID |
| `GET /api/v1/repositories/{id}/commits?ref=...` | 首次解析 ref，响应含 resolved_oid，后续固定该快照分页 |
| `GET /api/v1/repositories/{id}/tree?oid=...&path=...` | 路径下条目、mode、类型、OID |
| `GET /api/v1/repositories/{id}/blob?oid=...&path=...` | 原始内容流及内容长度，禁止作为 HTML 执行 |
| `GET /api/v1/repositories/{id}/diff?base_oid=...&head_oid=...` | 结构化文件摘要和受限 patch，超限显式标识 |
| `POST /api/v1/repositories/{id}/branches` | name/start_oid，必须不存在；禁止隐式覆盖 |
| `DELETE /api/v1/repositories/{id}/branches/{encoded_name}` | expected_oid，默认分支不得删除 |
| `POST /api/v1/repositories/{id}/commits` | [03](03-公共接口与数据约定.md) 批量文件命令，CAS 提交 |
| `GET/PUT /api/v1/repositories/{id}/branch-rules` | Maintainer 配置保护规则，带版本条件 |

默认主分支保护：禁止 force/delete，普通写入可按规则关闭；P2 开启“仅 PR 合并”后 direct push、网页和知识库直接写入都拒绝，用户需提交到普通分支再开 PR。首期规则只做精确 ref 匹配，避免 glob 优先级陷阱。

Commit author 可记录用户展示名，但可信操作者是 Principal，committer 标识 Hub；权限不得根据 commit 中作者名判断。API 不允许任意 Git 配置、可执行 hooks 或 `--upload-pack` 等选项。

## 5. 文件提交实现与合并端口

文件提交在写锁内读取 expected head，基于其 tree 应用全部修改，用 Git plumbing 生成 blob/tree/commit，再以 `update-ref` 对 old OID 做 CAS。可使用每操作独立临时 index，但不能使用进程全局环境污染并发操作。失败生成的不可达对象由之后 GC 清理，不更新 ref。

合并端口只接受 Collaboration 创建的 AuthorizedMergeCommand，核验 source/target 当前 OID、目标策略与 PR 版本。P2 首期仅实现 fast-forward 和普通三方 merge commit，不提供 rebase/squash 多策略。三方 merge 使用已固定版本并验证的 Git 能力；临时工作区/merge-tree 实现选一条经 P0 验证后冻结，冲突不更新任何 ref。

相同 OID 的重复合并返回已有操作结果。新提交使评审失效的规则在 [10](10-多人协作与评审.md) 中定义。

## 6. 故障、恢复与耦合

git_operations/outbox 的恢复协议见 [02](02-总体架构与模块边界.md)。未确认操作使仓库暂停一切新写入与维护变更，直到 refs 结果核对并持久确认；不能在后续 push 覆盖证据后仅靠 rescan 猜测合并是否成功。每次已确认 refs 变更发布 RepositoryRefsChanged；活动、知识索引、PR 刷新可重试，不能阻塞已成功的 push。

依赖目录只读端口、授权端口、ProcessRunner、operation/outbox 基础设施。Repository 不读 PR/知识库表，不负责发邮件或执行构建。

磁盘满、Git 进程异常、hook IPC 失败在写入前尽量拒绝；若 ref 已改变则进入核对而不是假装失败。超时不是“Git 一定没提交”，客户端必须查询 operation 或重新读取 ref。

## 7. 验收

真实 Git 客户端测试空/非空 clone、fetch、push、401 凭据重试、标签、多 ref 与 atomic push、分支保护、权限撤销、二进制 pack 和 HTTP 取消。

并发测试同时 push/网页/知识编辑到同一分支只允许基于正确 head 的操作成功，其余返回冲突；杀死服务/DB确认失败后检查 refs 与操作状态恢复。Windows 特别测试中文/空格路径、hook 环境、长路径、大小写冲突和子进程取消。
