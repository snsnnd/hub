# 仓库生命周期补全 — 任务清单（Tasks）

规格：[spec.md](spec.md)
执行顺序固定为“先契约后代码”，每步完成即自检，不跨步提前改代码。

## T1 契约先行：OpenAPI

- [x] `api/openapi.json`：`/api/v1/repositories/{id}` 增加 `patch`/`delete`；新增 `/archive`、`/restore` 两个 `post`；新增 `UpdateRepositoryRequest`；`Repository.state` 加 `archived`。
- 自检：`python -c "import json;json.load(open('api/openapi.json'))"` 通过；每个操作都有 `tags`、`responses`。

## T2 契约先行：接口实施契约

- [x] `docs/15-接口实施契约.md` §2 补生命周期不变量；§3 移除“仓库改名/归档/删除”；补 purge CLI 说明。
- 自检：与 spec §3 的错误码/权限表逐条一致。

## T3 数据模型 v4

- [x] `src/platform/database.cpp`：`Migrate()` 版本上限改 4；新增 `if (version < 4)`：`ALTER TABLE ... ADD COLUMN deleted_at` + `CREATE INDEX repository_deleted` + 记录 4。
- 自检：旧 schema 3 数据库启动后 `MAX(version)=4`，`repository_repositories` 有 `deleted_at` 且默认 0。

## T4 Store 层

- [x] `src/repository/store.hpp/.cpp`：`Find`/`List` 过滤 `deleted_at=0`；新增 `Update`、`SetLifecycle`、`MarkDeleted`、`DeletedBefore`、`Purge`。
- 自检：CAS 用 `sqlite3_changes(db)==1`；SQL 只出现在 Store。

## T5 Git 服务层

- [x] `src/repository/git.hpp/.cpp`：新增 `data_dir_`；`MoveToTrash`、`RestoreFromTrash`、`PurgeTrash`、`SetDefaultBranch`。
- 自检：`SetDefaultBranch` 先校验 ref 存在再改 HEAD；不存在返回 409 `REF_NOT_FOUND`；git 不可用 503。

## T6 应用层用例

- [x] `src/app/application.hpp/.cpp`：新增 `UpdateRepository`、`ArchiveRepository`、`RestoreRepository`、`DeleteRepository`、`PurgeDeletedRepositories` 与 `Impl::LoadRepository`。
- 自检：权限（write / refs.manage / project.manage）、状态机、`MatchVersion`、事件类型、DB 锁外调用 git 全部符合 spec §5.4。

## T7 传输层路由

- [x] `src/transport/server.cpp`：`repositories/{id}` 支持 GET/PATCH/DELETE；新增 `archive`/`restore` POST。
- 自检：未知字段 400、非 UUID 400、缺 `If-Match` 428；204 无 body。

## T8 核心测试

- [x] `tests/core_tests.cpp`：新增 `TestRepositoryLifecycleManagement()` 并注册；覆盖 spec §6 的 1—5 类断言。
- 自检：Debug 下 `ctest -R core` 通过。

## T9 HTTP 端到端测试

- [x] `tests/http_e2e.py`：新增 `test_15_repository_lifecycle()`（PATCH/archive/restore/delete + git 克隆与推送行为）。
- 自检：路由均被 OpenAPI 校验通过；归档后 push 失败、删除后 clone 失败。

## T10 运维与说明文档

- [x] `docs/wiki/13-Git仓库托管.md`、`09-传输层与HTTP接口.md`、`10-构建运行与运维.md`、`04-数据模型与持久化.md`、`11-测试与验收.md`、`HANDOFF.md` 同步。
- 自检：文档中出现的命令、路径、错误码与实现完全一致。

## T11 全量验证

- [x] `cmake --build --preset linux-debug && ctest --preset linux-debug --output-on-failure`
- [x] `cmake --build --preset linux-release && ctest --preset linux-release --output-on-failure`
- [x] `cmake --build out/build/core-asan && ctest --test-dir out/build/core-asan`
- [x] 手工：服务运行时 `hub-admin repository purge` 报 `INSTANCE_IN_USE`；停服后输出 `Purged N repositories`。

## 完成定义（DoD）

1. T11 三条命令全绿，无新增警告。
2. 归档/删除/清理的磁盘与 DB 双态都有测试证据。
3. 文档与 OpenAPI 无遗漏，且没有创建 git 提交。
