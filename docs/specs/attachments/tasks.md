# 任务清单：附件与对象存储 API（已完成）

Hub 0.5.0 / schema 6 / OpenAPI 0.6.0。规格见 [spec.md](spec.md)。未创建 git 提交。

## T1 schema 6 迁移

- [x] `src/platform/database.cpp` 追加 `version < 6`：`file_attachments` + 两个索引。
- [x] 迁移版本上限从 5 改为 6。
- [x] `TestV1Migration` 升级到 v6 并验证新表。

## T2 存储层

- [x] `src/attachment/object_store.{hpp,cpp}`：key 生成、临时写入、sha256、原子 rename、删除、临时清理。
- [x] `src/attachment/store.{hpp,cpp}`：Insert/Find（含仓库存活校验）/MarkDeleted/KeysForRepository/ExpiredDeleted/Remove。
- [x] `CMakeLists.txt` 加入两个源文件。
- [x] `src/contracts/models.hpp`：`Attachment`、`AttachmentContent`。

## T3 应用层

- [x] `CreateAttachment`：`repository.write`、`ready`、字段校验、写对象后插行、失败回滚。
- [x] `GetAttachment` / `OpenAttachmentContent`：`repository.read`、仓库存活、对象缺失 503。
- [x] `DeleteAttachment`：`project.manage`（设计稿的 `repository.manage` 不存在）、`If-Match` 版本、软删除。
- [x] `PurgeDeletedAttachments(cutoff)`：超期软删除行；构造时连同临时文件一起清理。
- [x] `PurgeDeletedRepositories` 先删对象文件再清行。

## T4 传输层 + OpenAPI

- [x] `POST /api/v1/repositories/{id}/attachments`（multipart，201 + Location）。
- [x] `GET /api/v1/attachments/{id}`、`GET .../content`、`DELETE .../{id}`。
- [x] 附件上传路径绕过 1 MiB JSON 体积检查，沿用 128 MiB 传输上限。
- [x] `Content-Disposition` ASCII 回退名 + `filename*`；忽略 `Range`。
- [x] `api/openapi.json`：4 个新操作、schema、响应；`info.version` 0.6.0。

## T5 CLI

- [x] `hub-cli attachment upload|get|download|delete`。
- [x] 用法行与 `PrintGroupUsage` 同步。

## T6 测试

- [x] `tests/core_tests.cpp`：`TestAttachments`。
- [x] `tests/http_e2e.py`：`test_18_attachments`。
- [x] `tests/cli_e2e.py`：`test_11_attachment`。
- [x] Debug/Release `ctest` 3/3 通过；ASAN core 通过。

## T7 文档同步

- [x] `docs/15-接口实施契约.md`：附件小节、错误码、未实现清单、偏差。
- [x] `docs/07-文件与附件管理.md`：实施状态行与 §4—6 偏差。
- [x] `docs/03`、`docs/12`（备份包含对象目录）核对。
- [x] `docs/wiki/04`、`08`、`09`、`11`、`14`、`README` 与新增 `wiki/16`。
- [x] `HANDOFF.md`：版本、能力表、验证结论、后续规划。
