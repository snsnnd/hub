# 文件与知识库 API 规格（Hub 0.4.0 切片）

> 历史切片目标版本：Hub 0.4.0，schema 5，OpenAPI 0.5.0。当前整合版本为 Hub 0.5.0 / schema 6 / OpenAPI 0.6.0，见 [Wiki README](../../wiki/README.md) 与 [接口实施契约](../../15-接口实施契约.md)。
> 权威设计：[08-仓库知识库与检索](../../08-仓库知识库与检索.md)、[07-文件与附件管理](../../07-文件与附件管理.md)、[06-Git托管与版本操作](../../06-Git托管与版本操作.md)、[03-公共接口与数据约定](../../03-公共接口与数据约定.md)。
> 本页只记录本片**实际实现**的契约与偏差；与设计文档冲突时以本页和 OpenAPI 为准，并在文档同步阶段修正设计文档的实施状态行。

## 1. 范围

**做**

1. 通用批量文件提交 `CommitChanges`：单次提交内 add/update/delete/rename，ref CAS，暴露为 `POST /api/v1/repositories/{id}/commits`。
2. 知识库写门面 `POST /api/v1/repositories/{id}/knowledge/commits`：同一 `CommitChanges` 实现，额外强制路径位于知识目录内且为已配置扩展名的普通文件。
3. 知识库只读：`tree`、`page`、`search`、`index-status`。
4. 索引：schema 5 新增 `kb_index_state`、`kb_documents`、`kb_search`（FTS5 trigram）；push / 提交成功后**同步**重建该仓库索引，失败记录 `last_error`，不阻塞已成功的 refs 更新。
5. 可配置解析范围：知识目录与文件扩展名由服务端选项配置，默认 `.hub/knowledge` + `md`。

**不做**（本片明确不实现，不要按此调用）

- 附件、对象存储、multipart 上传（`docs/07 §4`）。
- `POST .../knowledge/reindex`（202 + job）：没有任务系统；索引在 push/提交后同步重建，失败可再次 push 触发。
- 知识页重定向表、向量检索、PDF/OCR、全仓代码索引（跨仓库搜索已由后续扩展实现，见 §6.1）。
- 分支保护与 PR 合并门禁（`docs/06 §4` 的 P2 项）；本片写入只做 ref CAS，不判断保护规则。

## 2. 权限

| 端点 | action |
|---|---|
| `GET .../knowledge/tree`、`page`、`search`、`index-status` | `repository.read` |
| `POST .../knowledge/commits`、`POST .../commits` | `repository.write` |

无权限与资源不存在统一 404 `NOT_FOUND`；`provisioning`、已删除仓库 404；`ready`/`archived`/`reconciling` 可读，写仅 `ready`（否则 409 `REPOSITORY_NOT_WRITABLE`）。

## 3. `CommitChanges` 契约

请求：

```json
{
  "branch": "refs/heads/main",
  "expected_head_oid": "…40 hex… 或 null",
  "message": "更新知识库首页",
  "changes": [
    {"op": "upsert", "path": ".hub/knowledge/index.md", "text": "# 首页\n"},
    {"op": "upsert", "path": ".hub/knowledge/a.txt", "content_base64": "aGVsbG8="},
    {"op": "delete", "path": ".hub/knowledge/old.md"},
    {"op": "rename", "from": ".hub/knowledge/a.md", "to": ".hub/knowledge/b.md"}
  ]
}
```

规则：

- `branch` 必须是 `refs/heads/*`，其余 400。
- `expected_head_oid` 必填字段：40 位十六进制，或 `null` 表示“该分支尚不存在”。与磁盘实际值不一致返回 409 `REF_CONFLICT`，`details` 含 `current_oid`/`expected_oid`。不读最新值后静默覆盖。
- `message` 1—4096 字节，去首尾空白后非空。
- `changes` 1—100 项。`op` 只接受 `upsert`/`delete`/`rename`；`upsert` 同时覆盖新增与修改。
- `upsert` 必须且只能含 `text`（UTF-8，≤2 MiB）或 `content_base64`（解码后 ≤2 MiB）；同时出现或都不出现 400。
- `rename` 的 `from` 必须存在，否则 400；`rename` 保留旧 blob 内容与 mode。
- 一批内重复路径、或一个路径是另一路径的目录前缀，400。
- 路径：仓库相对 POSIX 路径，拒绝绝对路径、空段、`.`、`..`、`.git` 段、反斜杠、控制字符、Windows 保留名（`CON`/`NUL` 等）与结尾点/空格；>4096 字节 400。
- 所有变更合并为一个提交：要么产生一个 commit 并 CAS 更新 ref，要么不更新 ref。失败遗留的不可达对象交给后续 GC。
- 成功 201，返回 `{operation_id, commit_oid, head_oid}`；`Location` 指向 `GET .../commits/{commit_oid}`。
- 失败：CAS 失败 409 `REF_CONFLICT`；分支不存在且 `expected_head_oid` 非 null 时同样 409；仓库 `reconciling` 409 `REPOSITORY_NOT_WRITABLE`。
- 提交写入 `git_operations`（`prepared` → `confirmed`），并追加 `RepositoryRefsChanged` 事件，与 push 共用同一套复核路径与仓库级写锁。

知识门面额外规则：

- 每个变更路径（含 `rename` 的 `from`/`to`）必须以 `<knowledge_root>/` 开头，且扩展名在配置列表内；否则 400 `INVALID_PATH`。
- `expected_head_oid` 语义相同；默认分支提交成功后会触发索引重建。

## 4. 知识目录与导航

- 知识目录默认 `.hub/knowledge`，按仓库内容读取，不复制正文到数据库（数据库只存派生索引）。
- `GET .../knowledge/tree?ref=…`：解析 ref（省略时默认分支），递归列出知识目录下所有匹配扩展名的 blob。
  - 响应 `{ref, resolved_oid, root, items:[{path,name,type:"page",size}], truncated}`；`items` 按 `path` 升序；最多 2000 项，超出 `truncated=true`。
  - 目录不存在 → `items=[]`，`resolved_oid` 正常返回；空仓库（无默认分支）→ 200 + `resolved_oid=null` + 空 `items`。
- `GET .../knowledge/page?path=…&ref=…` 或 `?path=…&oid=…`：
  - `path` 必填且必须位于知识目录内；`oid` 为 40 位十六进制提交 OID，`ref` 语义同 tree；两者同时出现 400。
  - 响应 `{ref, source_oid, path, title, blob_oid, size, content}`。
  - `title` 取首个一级标题（`# `）文本，否则取文件名；`content` 是 UTF-8 Markdown 原文；非 `.md` 扩展名的页面（例如配置了 `txt`）`title` 取文件名。
  - 文件不存在 404 `NOT_FOUND`；文件超过 2 MiB 413（沿用 blob 读取上限）。
- 导航以路径与文件名排序，不提供拖拽排序表，不做重定向。

## 5. 索引

表结构（schema 5，迁移见 `src/platform/database.cpp`）：

```sql
kb_index_state(repository_id PK, indexed_oid, root, page_count, status, last_error, updated_at)
kb_documents(repository_id, path, title, blob_oid, size, PRIMARY KEY(repository_id,path))
kb_search  -- FTS5(repository_id UNINDEXED, path UNINDEXED, title, body, tokenize='trigram')
```

- `status` 只存 `empty` / `ready` / `error`；对外的 `index-status`/`search` 会实时比较 `indexed_oid` 与默认分支当前 OID，不同则对外报告 `stale`。
- 重建流程：解析默认分支 OID → 递归读取知识目录 → 生成文档集合（读取失败的单个文件跳过并计入 `last_error` 摘要）→ 单事务 `DELETE` 旧行 + 批量插入 `kb_documents`/`kb_search` + upsert `kb_index_state`。不持长事务、不持整个仓库写锁。
- 触发点：
  - `POST .../commits`、`POST .../knowledge/commits` 成功且目标分支是默认分支；
  - Smart HTTP push 的 refs 复核结果为 `confirmed` 且确有 ref 变化（`info/refs` 发现请求不触发）。
- 索引失败不回滚提交、不改变 refs；写入 `status=error` 与 `last_error`，读取端继续返回旧索引并标记 `stale`。
- 默认分支切换（`PATCH .../repositories/{id}` 改 `default_branch`）与归档/删除：
  - 归档不影响索引可读性；
  - 删除进入回收站后索引行随仓库行一起清理；物理清理时显式删除 `kb_search` 行（FTS 表无外键）。
- 重建是整仓重建，不做增量 diff（`docs/08 §5` 允许）。

## 6. 检索

`GET .../knowledge/search?q=…&limit=…`

- 只搜默认分支的当前索引；`limit` 1—50，默认 20。
- `q` 1—200 字节 UTF-8，去除首尾空白后非空。
- 按 Unicode 码点计数：≥3 个字符走 FTS5 trigram 字面匹配（`MATCH` 参数绑定，查询串用双引号包裹并转义内部 `"`，不开放任意 MATCH 语法）；1—2 个字符走限定仓库的 `LIKE`，转义 `%`/`_`/`\`，最多扫描 201 行，发现仍有更多命中返回 400 `QUERY_TOO_BROAD`。
- 响应 `{query, status, indexed_oid, hits:[{path,title,snippet,score,source_oid}]}`。
  - `snippet` 为纯文本（已去除基础 Markdown 标记），最多 240 字节，命中词用 `[` `]` 标出；前端负责转义。
  - `score` 为数值，越大越相关；trigram 路径基于 `bm25` 取反，LIKE 路径固定 0。
  - 每条命中带 `source_oid`（= `indexed_oid`），不同 OID 的结果不混在同一快照里。
- 索引未就绪（`empty`）返回空 `hits`；`stale` 返回旧结果并如实标注；`error` 返回旧结果 + `last_error` 由 `index-status` 提供。
- 空仓库、无知识目录：`status=empty`，`hits=[]`，200。

## 6.1. 后续扩展：全局跨仓库搜索（当前已实现）

- `GET /api/v1/knowledge/search?q=…&limit=20`，复用 `Principal/CanReadRepository`；人类个人/团队/管理员与 Agent 当前 Grant、repository.read scope、project_ids/repository_ids 共同决定仓库范围。先授权，后搜索；没有权限时返回空 hits，不泄露不可读命中或其计数。
- 参数限制、字面 FTS5 trigram/转义 LIKE、参数绑定均沿用单仓库实现；短查询在全局可读范围内命中超过 limit 即 400 `QUERY_TOO_BROAD`。不做向量搜索。
- 返回 `{query,limit,hits:[{repository_id,project_id,repository_slug,repository_name,path,title,snippet,score,source_oid,blob_oid}]}`；每条结果对应所属仓库的存储索引代，可能是旧代，不宣称跨仓库统一 Git 快照或整体 ready。项目仅返回仓库已有的 project_id，不扩展为父项目名称/描述。
- 排序：score 降序，repository_id/path 升序；LIKE score=0。只实现 limit（1—50，默认20），**没有 cursor、offset、next_cursor、总数或跨请求快照**，未知参数400。稳定性只保证索引/ACL 未变化的情况。
- 原有单仓库搜索请求与响应兼容。全局查询不遍历 Git、不隐式刷新索引；新鲜度仍通过单仓库 index-status 查询。
- 代码、性能边界与测试证据见 [Wiki 15 §9](../../wiki/15-知识库索引与检索.md)。

## 7. 实现结构

- `src/knowledge/index.{hpp,cpp}`：`KnowledgeIndex`，依赖 `platform::Database` 与 `repository::GitService`；只读 Git 对象，不执行写命令，不访问协作表。
- `src/repository/git.{hpp,cpp}`：新增 `CommitChanges`、`DefaultBranchOid`、`GitHttpResponse::refs_changed`。
- `src/app/application.{hpp,cpp}`：授权、路径/请求校验、知识门面约束、提交后与 push 后的索引刷新。
- `src/transport/server.cpp`：路由与 JSON 序列化。
- 配置：`hub-server --knowledge-root PATH --knowledge-extensions LIST`（逗号分隔，默认 `.hub/knowledge` 与 `md`），经 `Application` 构造参数传入；`hub-admin`/`hub-cli` 不需要。

## 8. 错误码新增

| HTTP | code | 场景 |
|---|---|---|
| 400 | `INVALID_PATH` | 路径不在知识目录/扩展名不允许/不可移植名称 |
| 409 | `REF_CONFLICT` | `expected_head_oid` 与当前分支值不一致 |
| 400 | `QUERY_TOO_BROAD` | 1—2 字符检索命中过多 |

其余沿用 `INVALID_ARGUMENT`、`NOT_FOUND`、`REPOSITORY_NOT_WRITABLE`、`PAYLOAD_TOO_LARGE`、`GIT_UNAVAILABLE`、`GIT_STORAGE_ERROR`。

## 9. 测试计划

`tests/core_tests.cpp`（`TestKnowledge`）

1. 空仓库：tree 空、page 404、search `empty`、index-status `empty`。
2. `CommitChanges`：新增两个 `.md`（含中文标题）→ 单提交；`expected_head_oid=null` 建分支；再次提交用旧 OID 409 `REF_CONFLICT`；rename 与 delete 生效；重复路径 400；`..` 路径 400。
3. 知识门面：目录外路径、非 `.md` 扩展名 400 `INVALID_PATH`。
4. 索引与检索：默认分支提交后 `ready`、`indexed_oid` = head；3 字中文、英文子串命中；1 字命中；`limit` 生效；无知识目录仓库 `empty`。
5. 权限：Viewer 不可写；非成员读 404。
6. 删除仓库后 `kb_search`/`kb_documents` 行清理。

`tests/http_e2e.py`（`test_17_knowledge`）

- push 含 `.hub/knowledge/*.md` 后：tree/page/search/index-status 全链路，含中文三字与二字查询、空态、越权 404、非法路径 400、过期 `expected_head_oid` 409、未知查询参数 400。
- `POST .../commits` 与 `POST .../knowledge/commits` 的 201 形状、`Location`、CAS 冲突。

`tests/cli_e2e.py`

- `hub-cli repo knowledge tree|page|search|status` 的正常输出与 `--json`（含空仓库 `empty`、缺参退出码）。
- 知识写入不在 CLI 范围：用 `POST .../knowledge/commits` 或 `git push`，避免在 CLI 里重复一套 JSON 变更语法。

## 10. 验收口径

- 网页/CLI 写 `.hub/knowledge` 与外部 `git push` 写同一目录，两种来源在 tree/page/search 上呈现一致。
- 同一 head 两人提交只有一方成功；失败方得到 409 而不是覆盖。
- 任意历史 OID 可读；搜索结果明确标注 `source_oid`。
- 索引失败不影响 push/提交成功，`index-status` 能说明失败原因。
