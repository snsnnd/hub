# 仓库生命周期补全 — 实施规格（Spec）

状态：已批准并实施完成（2026-12-04，Debug/Release/ASAN 全绿）
范围切片：仓库改名、归档/恢复、删除（回收站 + 离线清理）、默认分支变更
基线（历史切片）：Hub 0.3.0，schema 3 → 4，OpenAPI 0.3.0。当前整合版本为 Hub 0.5.0 / schema 6 / OpenAPI 0.6.0，见 [Wiki README](../../wiki/README.md)。

## 1. 目标

把 `repository_repositories.state` 中已存在但从未写入的 `archived` 真正用起来，并补齐仓库创建之后的全部生命周期写操作；所有新能力必须先落契约（OpenAPI + docs/15 + wiki），再落代码与测试。

## 2. 已定稿决策

| 决策点 | 结论 |
| --- | --- |
| 改名范围 | `name`、`slug`、`description` 均可改；`slug` 保持工程内唯一；`clone_url` 用 UUID，不受影响；磁盘目录不动 |
| 默认分支 | 同一 `PATCH` 内支持；只允许 `state=ready`；目标分支必须是磁盘上已存在的 `refs/heads/<branch>`；同时更新 bare 仓库 `HEAD` |
| 归档语义 | 只读冻结写：clone/fetch 可用，push 与 refs/默认分支变更拒绝；列表默认仍返回归档仓库；恢复即回 `ready` |
| 删除形态 | 软删除 + 回收站：`<data>/repositories/<id>.git` 移动到 `<data>/trash/<id>.git`，DB 记 `deleted_at`；对外立即 404；物理清理走离线 CLI |
| 保留策略 | `hub-admin repository purge`，默认保留 30 天，`--retention-days` 可调；与 reconcile 一样占用实例锁，服务运行时 `INSTANCE_IN_USE` |
| 删除返回码 | `204 No Content` |
| 归档/恢复返回码 | `200` + Repository JSON（带新 `version`/`ETag`） |

## 3. HTTP 契约（新增/扩展）

所有写操作要求 `If-Match: "vN"`，缺失 428，非法 400，落后 409 `VERSION_CONFLICT`；`provisioning` 与已删除一律 404。

### 3.1 `PATCH /api/v1/repositories/{id}`

- 权限：元数据字段 `repository.write`；`default_branch` 额外要求 `repository.refs.manage`。
- 请求体（至少一个字段，未知字段 400）：`name`、`slug`、`description`、`default_branch`。
- 校验：沿用 `ValidateName/ValidateSlug/ValidateDescription`；`default_branch` 1—255 字节、不以 `-` 开头、通过 `git check-ref-format --branch`。
- 状态：`reconciling` → 409 `REPOSITORY_RECONCILING`；`default_branch` 在 `archived` 下 → 409 `REPOSITORY_ARCHIVED`；`name/slug/description` 在 `ready|archived` 下均可改。
- 分支存在性：磁盘 `refs/heads/<branch>` 不存在 → 409 `REF_NOT_FOUND`。
- slug 冲突 → 409 `ALREADY_EXISTS`（DB 唯一约束）。
- 成功：200，`version+1`，`ETag: "vN+1"`；事件 `RepositoryChanged`。
- 副作用顺序：先 `git symbolic-ref HEAD`，再 DB CAS；DB 失败时尽力把 HEAD 改回旧分支后抛错。

### 3.2 `POST /api/v1/repositories/{id}/archive`

- 权限：`project.manage`（Owner 或系统管理员）。
- 前置：`state == ready` 且无 pending git 操作；否则 409 `REPOSITORY_STATE_CONFLICT`。
- 成功：200，`state=archived`、`version+1`、事件 `RepositoryArchived`。
- 已归档效果：Git 读路径不变；写路径由既有实现返回 409 `REPOSITORY_NOT_WRITABLE`（`git.cpp` + `hook_main.cpp` 两层），默认分支变更返回 409 `REPOSITORY_ARCHIVED`。

### 3.3 `POST /api/v1/repositories/{id}/restore`

- 权限：`project.manage`。
- 前置：`state == archived`，否则 409 `REPOSITORY_STATE_CONFLICT`。
- 成功：200，`state=ready`、`version+1`、事件 `RepositoryRestored`。

### 3.4 `DELETE /api/v1/repositories/{id}`

- 权限：`project.manage`。
- 前置：`state in (ready, archived)`；`reconciling` 或存在 pending 操作 → 409 `REPOSITORY_RECONCILING`。
- 步骤：`repositories/<id>.git` → `trash/<id>.git`（同卷 rename；源不存在视为已清理）→ DB `deleted_at=NowMs()`、`version+1` → 事件 `RepositoryDeleted`。DB 失败则把目录移回。
- 成功：204。此后详情/列表/Git 一律 404；slug 在清理前不可复用。

### 3.5 离线清理 `hub-admin repository purge`

```
hub-admin repository purge --data-dir PATH [--retention-days N]   # 默认 30
```

- 占用实例锁；删除 `deleted_at <= now - N天` 的 DB 行与对应 `trash/<id>.git`；输出 `Purged N repositories`。
- 磁盘目录缺失不报错；存在但 DB 行不在的孤儿目录不在本期处理。

## 4. 数据模型（schema 4）

`src/platform/database.cpp` `Database::Migrate()`：

- `version > 4` 抛 503 `SCHEMA_VERSION_UNSUPPORTED`。
- 新增 `if (version < 4)` 阶梯：
  - `ALTER TABLE repository_repositories ADD COLUMN deleted_at INTEGER NOT NULL DEFAULT 0 CHECK(deleted_at>=0);`
  - `CREATE INDEX repository_deleted ON repository_repositories(deleted_at);`
  - 记录 `schema_migrations(4, NowMs())`。
- 不改已发布的 1/2/3 DDL；`state` CHECK 已含 `archived`，无需重建表。

## 5. 实现清单（仅改这些文件）

### 5.1 `src/platform/database.cpp`
`Migrate()`：版本上限 4 + 上述 v4 阶梯。

### 5.2 `src/repository/store.hpp` / `store.cpp`
- `Find`、`List` 的 SQL 追加 `AND deleted_at=0`（Find 条件改为 `WHERE id=? AND deleted_at=0`）。
- 新增：
  - `bool Update(const Repository& repository, std::int64_t expected_version)`：`UPDATE repository_repositories SET slug=?,name=?,description=?,default_branch=?,version=? WHERE id=? AND version=? AND deleted_at=0`，返回 `sqlite3_changes(db)==1`。
  - `bool SetLifecycle(const std::string& id, const std::string& from, const std::string& to, std::int64_t expected_version)`：`UPDATE ... SET state=?,version=version+1 WHERE id=? AND state=? AND version=? AND deleted_at=0`。
  - `bool MarkDeleted(const std::string& id, std::int64_t deleted_at, std::int64_t expected_version)`：`UPDATE ... SET deleted_at=?,version=version+1 WHERE id=? AND version=? AND deleted_at=0`。
  - `std::vector<std::string> DeletedBefore(std::int64_t cutoff)`：`SELECT id FROM repository_repositories WHERE deleted_at>0 AND deleted_at<=? ORDER BY deleted_at`。
  - `void Purge(const std::string& id)`：`DELETE FROM repository_repositories WHERE id=? AND deleted_at>0`（级联删 `git_operations`）。

### 5.3 `src/repository/git.hpp` / `git.cpp`
新增成员 `std::filesystem::path data_dir_;`（构造函数保存），新增公有方法：
- `void MoveToTrash(const std::string& id)`：确保 `trash/` 存在；`repositories/<id>.git` 存在才 rename 到 `trash/<id>.git`；目标已存在 → 503 `GIT_STORAGE_ERROR`。
- `void RestoreFromTrash(const std::string& id)`：`trash/<id>.git` → `repositories/<id>.git`，用于 DB 失败回滚。
- `void PurgeTrash(const std::string& id)`：`remove_all(trash/<id>.git)`，缺失忽略。
- `void SetDefaultBranch(const std::string& id, const std::string& branch)`：先复用 `Prepare` 的 `check-ref-format --branch` 校验（失败 400 `INVALID_ARGUMENT`）；`git --git-dir=<bare> show-ref --verify --quiet refs/heads/<branch>` 失败 → 409 `REF_NOT_FOUND`；`git --git-dir=<bare> symbolic-ref HEAD refs/heads/<branch>` 失败 → 503 `GIT_STORAGE_ERROR`。

### 5.4 `src/app/application.hpp` / `application.cpp`
新增公有方法（`Impl` 内加 `Repository LoadRepository(const std::string& id)`：缺失/`provisioning` → 404）：
- `Repository UpdateRepository(const std::string& token, const std::string& id, std::int64_t version, const std::optional<std::string>& name, const std::optional<std::string>& slug, const std::optional<std::string>& description, const std::optional<std::string>& default_branch)`
- `Repository ArchiveRepository(const std::string& token, const std::string& id, std::int64_t version)`
- `Repository RestoreRepository(const std::string& token, const std::string& id, std::int64_t version)`
- `void DeleteRepository(const std::string& token, const std::string& id, std::int64_t version)`
- `int PurgeDeletedRepositories(std::int64_t cutoff_ms)`（无 token，仅 CLI 调用）

要点：`Authenticate` → 权限 → 状态 → `MatchVersion` → 事务内重读并 CAS → `AppendEvent`（`RepositoryChanged`/`RepositoryArchived`/`RepositoryRestored`/`RepositoryDeleted`）；不持 DB 锁做 git 子进程（Git 调用放在事务外）。

### 5.5 `src/transport/server.cpp`
把 `resource=="repositories" && parts.size()==4` 的 GET 分支扩展为 GET/PATCH/DELETE 联合块；新增 `parts.size()==5 && (parts[4]=="archive"||parts[4]=="restore") && method==POST`。复用 `Token/Version/ParseObject/EntityResponse/NoContent`，UUID 非法 400。

### 5.6 `api/openapi.json`
- `/api/v1/repositories/{id}`：新增 `patch`（`updateRepository`，`IfMatch`，`UpdateRepositoryRequest`，200 `Repository`）与 `delete`（`deleteRepository`，`IfMatch`，204 `NoContent`）。
- 新增 `/api/v1/repositories/{id}/archive`、`/api/v1/repositories/{id}/restore`：`post`，`IfMatch`，200 `Repository`。
- 新增 schema `UpdateRepositoryRequest`：`name`/`slug`/`description`/`default_branch` 均可选，`additionalProperties:false`，`minProperties:1`。
- `Repository.state` 枚举加 `archived`（已删除不暴露，不加枚举）。

### 5.7 文档
- `docs/15-接口实施契约.md`：§2 补生命周期不变量（改名/分支/归档只读/删除 404/回收站）；§3 删除“仓库改名/归档/删除”未实现条目，补 purge CLI 说明。
- `docs/wiki/13-Git仓库托管.md`：新增“仓库生命周期”小节（归档只读、HEAD 与默认分支、回收站路径）。
- `docs/wiki/09-传输层与HTTP接口.md`：路由表补 4 个操作。
- `docs/wiki/10-构建运行与运维.md`：`trash/` 目录与 `hub-admin repository purge` 运维说明。
- `docs/wiki/04-数据模型与持久化.md`：`deleted_at` 列与 v4 迁移。
- `docs/wiki/11-测试与验收.md`：新增用例清单。
- `HANDOFF.md`：§2/§3/§5/§7 同步（schema 4、新端点、purge）。

## 6. 测试计划

`tests/core_tests.cpp` 新增 `TestRepositoryLifecycleManagement()`（注册进 `main`）：
1. 改名 name/slug 成功且 `version+1`；重复 slug → 409 `ALREADY_EXISTS`；空字段 → 400；陈旧版本 → 409 `VERSION_CONFLICT`；Viewer 改名 → 404 `NOT_FOUND`；归档仓库可改名。
2. `default_branch`：空仓库改分支 → 409 `REF_NOT_FOUND`；预置 `refs/heads/trunk` 后可改并检查 `HEAD` 文件内容；`archived` 下 → 409 `REPOSITORY_ARCHIVED`。
3. 归档：Maintainer（无 `project.manage`）→ 404 `NOT_FOUND`；Owner 归档成功 `state=archived`；重复归档 → 409 `REPOSITORY_STATE_CONFLICT`；恢复回 `ready`；未归档时恢复 → 409。
4. 删除：删除后 `GetRepository`/`ListRepositories` 不再出现、`state` 行 `deleted_at>0`、`repositories/<id>.git` 不存在、`trash/<id>.git` 存在；重复删除 → 404。
5. 清理：`PurgeDeletedRepositories(NowMs()+1)` 返回 1，DB 行与 trash 目录均消失，slug 可再次创建。

`tests/http_e2e.py` 新增 `test_15_repository_lifecycle()`：
- PATCH：无 `If-Match` 428、`ETag` 推进、`{"slug": ...}` 改名后 `GET` 生效、空 body 400、陈旧 `If-Match` 409。
- archive：Viewer 403/404 口径、Owner 200、归档后 `git clone` 成功、`git push` 失败（stderr 含 `not writable`）、再次 archive 409、restore 200 后 push 成功。
- delete：204 后 `GET` 404、列表不含、`git clone` 失败；对 `reconciling` 仓库删除 → 409（可省略，核心测试已覆盖）。
- 所有新路由由 `request(..., declared=True)` 自动对照 OpenAPI，因此 OpenAPI 必须先落。

## 7. 验收与验证命令

全部在 WSL `d:\hub` 执行：

```
cmake --build --preset linux-debug && ctest --preset linux-debug --output-on-failure
cmake --build --preset linux-release && ctest --preset linux-release --output-on-failure
cmake --build out/build/core-asan && ctest --test-dir out/build/core-asan
```

手工端到端（可选）：`hub-admin repository purge --data-dir <data>` 在服务运行时输出 `INSTANCE_IN_USE`；停服后正常清理。

验收标准：
1. `ctest` Debug/Release 全绿，ASAN core 无告警。
2. 归档后 clone 可用、push 被拒；删除后全路径 404；purge 后磁盘与 DB 双清。
3. OpenAPI、docs/15、wiki/09/10/11/13、HANDOFF 与代码同批更新。

## 8. 明确不做

- 不做仓库转让/移动工程、不做 trash 列表与恢复 HTTP 入口、不做自动定时清理任务。
- 不做 slug 全局唯一、不做大小写归一化。
- 不改已发布 DDL，不引入后台调度器。
- 不创建 git 提交。

## 9. 审批

批准本规格后按 `tasks.md` 顺序执行；如需调整权限口径（例如归档改为 `repository.write`）或保留窗口默认值，请在本节提出。
