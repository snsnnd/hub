# 附件与对象存储 API 规格（Hub 0.5.0 切片）

> 目标版本：Hub 0.5.0，schema 13，OpenAPI 0.8.0。schema 6 首建；schema 13 在共享 schema 12 之上前向迁移附件 creator 与独立 Agent scopes。
> 权威设计：[07-文件与附件管理](../../07-文件与附件管理.md) §4—5、[03-公共接口与数据约定](../../03-公共接口与数据约定.md)、[15-接口实施契约](../../15-接口实施契约.md)。
> 本页只记录本片**实际实现**的契约与偏差；与设计文档冲突时以本页和 OpenAPI 为准，并在文档同步阶段修正设计文档的实施状态行。

## 1. 范围

**做**

1. schema 6 首建 `file_attachments`；schema 13 保留历史人类行，为 creator 增加互斥人类/服务账号外键。
2. 本地对象目录 `data/objects/`（唯一实现，不引入 S3/MinIO 与供应商 SDK）。
3. `POST /api/v1/repositories/{id}/attachments`：multipart 单文件上传，人类 `repository.write` / Agent `attachment.write`，返回 201 + 元数据。
4. `GET /api/v1/attachments/{id}`：元数据，人类 `repository.read` / Agent `attachment.read`。
5. `GET /api/v1/attachments/{id}/content`：二进制下载，同上权限，固定 `Content-Disposition`。
6. `DELETE /api/v1/attachments/{id}`：仅人类 `project.manage` + `If-Match`，对象保留 7 天后清理。
7. 启动清理临时文件和超期软删除附件；仓库物理清理同步删除其全部对象与行。
8. `GET /api/v1/repositories/{id}/attachments`：本仓库 ready 附件 UUID keyset 分页。
9. CLI 保持既有 `hub-cli attachment upload|get|download|delete`；本阶段不增加 Agent Job、Runner 管理或部署。

**不做**（本片明确不实现，不要按此调用）

- 跨仓库/跨上传去重、引用计数扫描、Git 历史引用分析。
- Range / 206 分段下载、断点续传、直传 URL、签名 URL。
- `kind=artifact` 构建制品（归属 Automation，未实现）；kind 只接受 `attachment`。
- 附件未引用扫描与自动清理策略。ready 列表/分页已实现。
- 图片缩略图、病毒扫描、内容嗅探改写、内联预览开关。
- 真实流式传输：Drogon 1.9 的 multipart 解析在传输层整体缓冲，见 §6 偏差。

## 2. 权限与可见性

| 端点 | 人类 action | Agent scope |
|---|---|---|
| `POST /api/v1/repositories/{id}/attachments` | `repository.write` | `attachment.write`，developer/maintainer Grant + 显式目标 repository_ids |
| `GET /api/v1/repositories/{id}/attachments`、`GET /api/v1/attachments/{id}`、`GET .../content` | `repository.read` | `attachment.read`，当前 Grant + project_ids 或精确 repository_ids |
| `DELETE /api/v1/attachments/{id}` | `project.manage` | 不开放，有效 Agent token 返回 403 |

两个附件 scope 独立，不要求 repository.read/write，也不隐式提供 Git 权限。project_ids 不扩大上传范围。每次请求验证 token 撤销/过期、服务账号 active、当前 Grant 和精确仓库；上传落库前再次验证。失效 token 返回 401；越权资源返回 404。客户端不能指定 creator/actor/delegation。

- 设计文档写的是 `repository.manage`，但现行能力表中不存在该 action；本片沿用仓库删除的 `project.manage`，同步时修正设计文档。
- 无权限与资源不存在统一 404 `NOT_FOUND`，不泄露附件是否存在。
- 附件可见性完全跟随所属仓库：仓库 `provisioning`、已软删除（`deleted_at!=0`）时下载与元数据一律 404。
- 上传仅允许仓库 `ready`；`archived`/`reconciling` 返回 409 `REPOSITORY_NOT_WRITABLE`。
- 删除允许仓库 `ready`/`archived`；`reconciling` 返回 409 `REPOSITORY_RECONCILING`（与仓库删除口径一致）。
- 跨仓库引用不继承页面权限：每次下载都按附件所属仓库重新判权。

## 3. 数据模型（schema 13）

```sql
CREATE TABLE file_attachments (
  id TEXT PRIMARY KEY NOT NULL,
  repository_id TEXT NOT NULL REFERENCES repository_repositories(id) ON DELETE CASCADE,
  kind TEXT NOT NULL CHECK(kind IN ('attachment')),
  display_name TEXT NOT NULL,
  object_key TEXT NOT NULL UNIQUE,
  content_type TEXT NOT NULL,
  size INTEGER NOT NULL CHECK(size>=0),
  sha256 TEXT NOT NULL,
  state TEXT NOT NULL CHECK(state IN ('ready','deleted')),
  creator_id TEXT REFERENCES iam_users(id),
  creator_service_account_id TEXT REFERENCES iam_service_accounts(id),
  created_at INTEGER NOT NULL,
  deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0),
  version INTEGER NOT NULL DEFAULT 1 CHECK(version>=1),
  CHECK((creator_id IS NOT NULL) != (creator_service_account_id IS NOT NULL))
);
CREATE INDEX file_attachments_repository ON file_attachments(repository_id,state,id);
CREATE INDEX file_attachments_deleted ON file_attachments(deleted_at);
```

- 只有上传成功、对象已落盘后才插入 `state='ready'` 行；不存在“上传中”行。
- 软删除置 `state='deleted'`、`deleted_at`、`version+1`，行保留用于审计与幂等 404 判定。
- 迁移版本上限为 13；v13 重建附件表与 token scope 约束，保留历史人类附件（含 deleted 行）及旧 scopes，不改共享 v12 Job 迁移。结构化响应 `creator={kind:user|service_account,id}`；兼容 creator_id 对人类保留 UUID，对 Agent 为 service_account:<id>，审计同样归因。

## 4. 上传

`POST /api/v1/repositories/{id}/attachments`，`Content-Type: multipart/form-data`。

表单字段：

| 字段 | 必填 | 规则 |
|---|---|---|
| `file` | 是 | 恰好一个文件 part；0—100 MiB |
| `kind` | 否 | 只接受 `attachment`（默认） |
| `display_name` | 否 | 1—255 字节 UTF-8、非全空白、不含控制字符/CR/LF；默认取文件 part 的 `filename` |

规则：

- `Content-Type` 不是 `multipart/form-data` → 415 `UNSUPPORTED_MEDIA_TYPE`。
- 缺少 `file` part、多个文件 part、重复文本字段 → 400 `INVALID_ARGUMENT`。
- 文件 part 无 `filename` 且未给 `display_name` → 400。
- 单文件 >100 MiB → 413 `PAYLOAD_TOO_LARGE`；传输层上限仍是 128 MiB。
- `content_type` 取自 part 头，空则 `application/octet-stream`；长度 >255 或含 CR/LF → 400。server 不因扩展名改写类型。
- 文件内容原样保存，不做换行转换、不解码 `Content-Transfer-Encoding`（该头非 `binary`/空时 400）。
- 处理顺序：校验权限与仓库状态 → 计算 sha256 与长度 → 写临时文件 → 同卷 rename 到对象路径 → 单事务插入行。
- 任一步失败：不留下可下载附件；临时文件删除；rename 后插行失败时尽力删除对象文件。
- 成功 201，`Location: /api/v1/attachments/{id}`，响应体：

```json
{
  "id": "uuid",
  "repository_id": "uuid",
  "kind": "attachment",
  "display_name": "设计稿.png",
  "content_type": "image/png",
  "size": 20480,
  "sha256": "64 hex",
  "state": "ready",
  "creator_id": "uuid",
  "creator": {"kind": "user", "id": "uuid"},
  "created_at": "2026-12-04T08:00:00Z",
  "version": 1,
  "download_url": "/api/v1/attachments/<id>/content"
}
```

- 不写 outbox 事件，不推进仓库 `version`。

## 5. 列表、读取与下载

`GET /api/v1/repositories/{id}/attachments`

- ready 行按 UUID id 升序；limit 默认 50、1—200；cursor 为上一页最后一项 id，响应 `{items,next_cursor}`，末页 next_cursor=null。
- 使用本仓库 `id > cursor` keyset，不查询 cursor 对应行；游标行被删除后仍可继续，未知/其它仓库 UUID 只当下界，不泄露其存在性。
- 非跨页快照：遍历期间插入且 id 小于 cursor 的行需重新遍历。每一页重新认证与判权，不携带旧授权。


`GET /api/v1/attachments/{id}`

- 返回与上传响应相同的字段（含 `download_url`），带 `ETag: "vN"`。
- 已软删除的附件 404。

`GET /api/v1/attachments/{id}/content`

- 200，`Content-Type` 为上传时记录值，`Content-Length` 为对象大小。
- `Content-Disposition: attachment; filename="<ASCII 回退名>"; filename*=UTF-8''<百分号编码原名>`；ASCII 回退名把非 ASCII 与控制字符替换为 `_`，为空时用 `attachment`。
- `Cache-Control: no-store`、`X-Request-Id`；不返回 ETag。
- `Range` 请求头被忽略，始终返回 200 全量；不声明 `Accept-Ranges`。
- 元数据存在但对象文件缺失 → 503 `STORAGE_UNAVAILABLE`（不伪装成 404）。
- 仓库已软删除或附件已软删除 → 404。

## 6. 删除、清理与生命周期

`DELETE /api/v1/attachments/{id}`

- 必须带 `If-Match: "vN"`：缺失 428 `PRECONDITION_REQUIRED`，格式错误 400，过期 409 `VERSION_CONFLICT`。
- 只对 `state='ready'` 行生效；重复删除 404。
- 成功 204，不返回实体；对象文件保留。

清理（不对外暴露端点）：

- 启动时删除 `data/objects/.tmp/` 下修改时间超过 24 小时的临时文件。
- 启动时删除 `deleted_at` 早于 7 天前的软删除行及其对象文件；先删文件再删行，行删除失败下次重试。
- `hub-admin repository purge` 路径：先收集该仓库全部 `object_key` 并删除文件，再由 `repository_repositories` 外键级联删除 `file_attachments` 行。
- 仓库软删除（回收站）不立即删除对象；期间下载 404。
- 清理只在启动或离线命令中执行，因此没有“下载中的对象被并发清理”的租约实现；该偏差写入设计文档状态行。

## 7. 对象存储

- 布局：`data/objects/<key[0:2]>/<key[2:4]>/<key>`；`key` 为 32 位小写十六进制（UUID 去横线），与显示名无关。
- 临时文件：`data/objects/.tmp/<uuid>`，与最终对象同卷，保证 rename 原子。
- 上传缓冲：传输层已把请求体读入内存（≤128 MiB），sha256 用 OpenSSL EVP 一次性计算后写盘；因此内存峰值与并发上传数成正比（worker 4 线程）。
- 下载路径由服务端根据 `object_key` 拼接，绝不使用用户文件名拼路径；`object_key` 入库前校验格式。
- 对象目录不含索引或清单文件；数据库是元数据唯一权威。

## 8. 错误码

| HTTP | code | 场景 |
|---|---|---|
| 415 | `UNSUPPORTED_MEDIA_TYPE` | 上传不是 multipart/form-data |
| 413 | `PAYLOAD_TOO_LARGE` | 单文件 >100 MiB 或请求体 >128 MiB |
| 400 | `INVALID_ARGUMENT` | 缺 `file`、多文件、重复字段、`kind` 非法、显示名/类型非法 |
| 409 | `REPOSITORY_NOT_WRITABLE` | 仓库非 `ready` 时上传 |
| 409 | `REPOSITORY_RECONCILING` | `reconciling` 时删除附件 |
| 503 | `STORAGE_UNAVAILABLE` | 元数据在但对象文件缺失、磁盘写入失败 |
| 428/409 | `PRECONDITION_REQUIRED`/`VERSION_CONFLICT` | `If-Match` 缺失/过期 |

其余沿用 `NOT_FOUND`、`PERMISSION_DENIED`（仅系统级）、`DATABASE_BUSY`。

## 9. 实现结构

- `src/attachment/store.{hpp,cpp}`：`Store`（SQL 读写、软删除、清理查询）。
- `src/attachment/object_store.{hpp,cpp}`：`ObjectStore`（key 生成、临时写入、原子发布、删除、临时清理）；接口不出现供应商类型。
- `src/app/application.{hpp,cpp}`：`CreateAttachment`/`GetAttachment`/`OpenAttachmentContent`/`DeleteAttachment`/`PurgeDeletedAttachments`，负责权限、仓库状态、字段校验与失败回滚。
- `src/transport/server.cpp`：multipart 解析、`Content-Disposition`、二进制响应、路由与 JSON 序列化。
- `src/contracts/models.hpp`：`Attachment`、`AttachmentContent`。
- `CMakeLists.txt`：加入两个新源文件。
- 配置：沿用 `--data-dir`，对象目录固定为 `<data>/objects`，本片不新增命令行开关。

## 10. 测试计划

`tests/core_tests.cpp`（`TestAttachments`）

1. 上传后元数据、sha256、大小正确；对象文件落在 `<data>/objects/...`。
2. 非成员/Viewer 上传被拒（404）；archived 仓库上传 409。
3. 显示名非法（空白、超长、含换行）400；`kind=artifact` 400。
4. 软删除：`If-Match` 版本推进、重复删除 404、下载 404、对象文件仍在。
5. 仓库软删除后下载 404；`PurgeDeletedRepositories` 后行与对象文件都消失。
6. 启动清理：伪造 25 小时前的 `.tmp` 文件被删；`deleted_at` 命中清理 cutoff 的软删除行与对象被删。

`tests/http_e2e.py`（`test_18_attachments`）

- 真实 multipart 上传（含中文文件名、二进制内容）→ 201 形状、`Location`、`download_url`。
- 下载内容逐字节一致，`Content-Type`/`Content-Disposition`（`filename*`）正确，未知 `Range` 仍 200。
- 越权 404、错误 Content-Type 415、缺 `If-Match` 428、过期版本 409、删除后 404、仓库删除后 404。
- OpenAPI 响应校验自动生效（`request()` 已按 spec 校验）。

`tests/cli_e2e.py`（`test_11_attachment`）

- `attachment upload/get/download/delete` 正常路径与 `--json`；缺参退出码；下载后文件字节一致。

## 11. 验收口径

- 上传中断/磁盘写失败不产生可下载半成品；临时垃圾可被启动清理回收。
- 无仓库权限无法通过直接拼 `/content` 绕过；删除仓库后下载立即 404。
- 中文文件名下载头可被常见客户端解析，服务端不把未知类型当可执行内联返回。
- 100 MiB 文件上传下载不导致进程崩溃或超时（受传输层 128 MiB 与 worker 队列约束）。
- 删除仓库物理清理后对象目录无残留、无悬空行。

## 12. 与设计文档的偏差（同步时写入 docs/07 / docs/15）

1. 上传不是真正的流式解析：传输层整体缓冲后再计算 sha256 并落盘；文档 §4 的“边写边计数”改为“先算后写”。
2. 没有下载租约与并发清理协调：清理只在启动/离线执行。
3. 附件列表/分页已实现；未引用上传与 Git 历史引用扫描仍不实现。
4. 删除权限实际使用 `project.manage`：设计文档的 `repository.manage` 不在现行能力表中，新增该 action 会牵动五种角色的能力表，超出本片范围。
5. `kind` 只开放 `attachment`，制品 `artifact` 留给 Automation 切片。
