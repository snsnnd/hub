# 任务清单：文件与知识库 API（已完成）

历史切片基线：Hub 0.4.0 / schema 5 / OpenAPI 0.5.0。当前整合版本为 Hub 0.5.0 / schema 6 / OpenAPI 0.6.0。全部完成，Debug、Release 与 ASAN 核心测试通过。不做 git 提交。

## T1 schema 5 迁移

- [x] `src/platform/database.cpp` 追加 `version < 5`：`kb_index_state`、`kb_documents`、`kb_search`（FTS5 trigram）。
- [x] 迁移版本上限从 4 改为 5。
- [x] `TestV1Migration` 升级到 v5 并验证新表。

## T2 Git 层

- [x] `GitHttpResponse::refs_changed`；`Serve` 写路径复核后按 operation 的 ref 差异置位。
- [x] `GitService::ResolveCommit` / `DefaultBranchOid`。
- [x] `GitService::CommitChanges`：仓库写锁、CAS 校验、临时 `GIT_INDEX_FILE`（read-tree / update-index / --index-info）、write-tree、commit-tree、update-ref。
- [x] 写 `git_operations` 并通过 `Reconcile` 收口、追加 `RepositoryRefsChanged`。
- [x] `RunGit` 支持额外环境变量与 stdin。

## T3 知识索引

- [x] `src/knowledge/index.{hpp,cpp}`：`Options`、`Refresh`、`Status`、`Tree`、`Page`、`Search`、`Purge`。
- [x] `CMakeLists.txt` 加入 `src/knowledge/index.cpp`。
- [x] Markdown 标题提取、去标记 body、snippet、UTF-8 边界截断。

## T4 应用层

- [x] `CommitRepositoryChanges` / `CommitKnowledgeChanges`（`repository.write`、`ready`、路径与批次校验、知识门面约束、默认分支提交后刷新索引）。
- [x] `GetKnowledgeTree/Page/Search/IndexStatus`（`repository.read`）。
- [x] `ServeGit` 在 `refs_changed` 时刷新索引，异常吞掉。
- [x] 删除仓库物理清理时先 `KnowledgeIndex::Purge`。
- [x] `Application` 第三构造参数 + `hub-server --knowledge-root/--knowledge-extensions`。

## T5 传输层 + OpenAPI

- [x] `POST /api/v1/repositories/{id}/commits`、`POST .../knowledge/commits`（201 + Location）。
- [x] `GET .../knowledge/tree|page|search|index-status`。
- [x] `api/openapi.json`：6 个新操作、8 个新 schema、5 个新响应；`info.version` 0.5.0。

## T6 CLI

- [x] `hub-cli repo knowledge tree|page|search|status`。
- [x] 知识写入不进 CLI（走 API 或 `git push`）。
- [x] `PrintGroupUsage` 与 `repo` 用法行同步。

## T7 测试

- [x] `tests/core_tests.cpp`：`TestKnowledge`。
- [x] `tests/http_e2e.py`：`test_17_knowledge`。
- [x] `tests/cli_e2e.py`：`test_10_knowledge`。
- [x] Debug/Release `ctest` 3/3 通过；ASAN core 通过。

## T8 文档同步

- [x] `docs/15-接口实施契约.md`：新增批量提交与知识库小节、错误码、未实现清单。
- [x] `docs/06`、`docs/07`、`docs/08`：实施状态行改为实际能力与偏差。
- [x] `docs/wiki/01`、`03`、`04`、`08`、`09`、`10`、`11`、`13`、`14`、`README` 与新增 `wiki/15-知识库索引与检索.md`。
- [x] `HANDOFF.md`：版本、能力表、未实现清单、验证结论、后续规划。
- [x] `docs/specs/knowledge/spec.md` 与本清单。
