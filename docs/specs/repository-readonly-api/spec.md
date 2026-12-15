# 仓库只读历史 API — 实施规格（Spec）

状态：已批准并实施完成（2026-12-04，Debug/Release/ASAN 全绿）
范围切片：`refs`、`commits`、commit 详情、`tree`、`blob`、`diff` 六个只读端点
基线（历史切片）：Hub 0.3.0，schema 4（无迁移），OpenAPI 0.3.0 → 0.4.0。当前整合版本为 Hub 0.5.0 / schema 6 / OpenAPI 0.6.0，见 [Wiki README](../../wiki/README.md)。

## 1. 目标

在不引入 Git 库依赖、不改磁盘布局、不新增写路径的前提下，让 HTTP 客户端（以及后续的 CLI）能够浏览仓库的引用、提交历史、目录树、文件内容与差异。所有能力只读，复用官方 `git` 子进程与既有 `RunProcess` 封装，复用 `repository.read` 权限口径。

本片只做接口；CLI 在其后单独一片实现，必须复用同一套 OpenAPI，禁止直连 SQLite 或磁盘。

## 2. 已定稿决策

| 决策点 | 结论 |
| --- | --- |
| 端点边界 | 六类：`refs`、`commits`、`commits/{oid}`（含文件统计）、`tree`、`blobs/{oid}`、`diff` |
| 响应形态 | 全部 JSON；不返回裸文件流，blob 用 base64 承载 |
| 提交分页 | 十进制偏移游标 `offset`，服务端用 `git log --skip`；每页上限 100，默认 30 |
| ref 口径 | 只接受 `refs/heads/*`、`refs/tags/*` 或 40 位十六进制 OID；省略时取仓库默认分支 |
| path 口径 | 仓库相对 POSIX 路径；拒绝绝对路径、空段、`.`、`..`、反斜杠与控制字符 |
| 权限 | 统一 `repository.read`；`archived` 可读，`provisioning` 与已删除一律 404 |
| 状态副作用 | 无：本片不写库、不写磁盘、不追加事件、不推进版本 |
| Git 实现 | 只用 `for-each-ref`/`rev-parse`/`log`/`show`/`diff-tree`/`diff`/`ls-tree`/`cat-file`，不手写对象解析 |
| 上限 | blob 2 MiB；diff patch 5 MiB；tree 单层 1000 项（超出截断标记）；refs 输出 4 MiB；commits 单页 100 |
| 错误口径 | 参数非法 400，对象/路径不存在 404，ref 不存在 409 `REF_NOT_FOUND`（沿用生命周期片），git 不可用/超时/超限 503 |

## 3. HTTP 契约（新增）

公共前提：

- 全部需要 `Authorization: Bearer <token>` 与 `repository.read`；无权限与不存在都返回 404，不泄露存在性。
- 仓库 `state` 为 `ready`/`archived` 时可用；`reconciling` 也允许读（历史数据未被冻结）。
- 未知查询参数 400；非 UUID 仓库 id 400。
- 所有响应带 `X-Request-Id` 与 `Cache-Control: no-store`，不带 ETag（不是可版本化实体）。

### 3.1 `GET /api/v1/repositories/{id}/refs`

```json
{"items":[{"name":"refs/heads/main","type":"branch","oid":"<40 hex>"}]}
```

- 覆盖 `refs/heads/*` 与 `refs/tags/*`，按 `name` 升序（`git for-each-ref` 默认顺序）。
- `type` 由前缀判定：`branch` / `tag`。
- annotated tag 的 `oid` 是 tag 对象本身；需要提交时由 `commits/{oid}` 用 `^{commit}` 剥离。
- 空仓库返回 `{"items":[]}`。
- 输出上限 4 MiB，超出 503 `PROCESS_OUTPUT_LIMIT`。

### 3.2 `GET /api/v1/repositories/{id}/commits?ref=&limit=&offset=`

```json
{
  "items":[{
    "oid":"<40 hex>","parents":["<40 hex>"],
    "author_name":"A","author_email":"a@b.c","authored_at":"2026-12-04T03:04:05.000Z",
    "committer_name":"A","committer_email":"a@b.c","committed_at":"2026-12-04T03:04:05.000Z",
    "subject":"initial"
  }],
  "next_offset":30
}
```

- `ref` 省略 → `refs/heads/<default_branch>`；`limit` 1—100 默认 30；`offset` 0—1000000 默认 0。
- 按提交时间倒序（`git log` 默认顺序），不跟随合并拆分。
- `next_offset` 为下一页偏移；没有更多时为 `null`。不返回总数。
- 只返回 subject，不返回完整 message（详情端点提供）。
- 默认分支在空仓库中不存在 → `{"items":[],"next_offset":null}`，不报错。
- 显式 `ref` 不存在 → 409 `REF_NOT_FOUND`；`ref` 语法非法 → 400。

### 3.3 `GET /api/v1/repositories/{id}/commits/{oid}`

```json
{
  "oid":"<40 hex>","parents":["<40 hex>"],
  "author_name":"A","author_email":"a@b.c","authored_at":"...","committer_name":"A",
  "committer_email":"a@b.c","committed_at":"...",
  "subject":"second","message":"second\n\nbody\n",
  "stats":{"files_changed":1,"insertions":1,"deletions":0},
  "files":[{"path":"c.txt","old_path":"a.txt","status":"renamed",
            "insertions":1,"deletions":0,"binary":false}]
}
```

- `oid` 接受 40 位十六进制（大小写不敏感，统一小写）；其它形式 400。
- 对象不存在或不是 commit（也不可剥离为 commit）→ 404 `NOT_FOUND`。
- `status` 枚举：`added`/`modified`/`deleted`/`renamed`/`copied`/`type_changed`/`unknown`（未知字母统一落到 `unknown`）。
- 二进制文件 `binary=true`，`insertions`/`deletions` 为 0。
- 根提交用 `--root` 展开，`parents` 为空数组。
- `message` 保留原始结尾换行；`subject` 是首行。

### 3.4 `GET /api/v1/repositories/{id}/tree?ref=&path=`

```json
{
  "ref":"refs/heads/main","oid":"<tree oid>","path":"src",
  "items":[{"name":"main.cpp","path":"src/main.cpp","type":"blob","mode":"100644",
            "oid":"<blob oid>","size":42}],
  "truncated":false
}
```

- `ref` 口径同 3.2；`path` 省略或空串表示根目录。
- `type` 枚举：`blob`/`tree`/`commit`（子模块）。
- `size` 仅 blob 有值，其它为 `null`。
- 条目按 git 输出顺序（名称字节序）。
- 单层超过 1000 项时只返回前 1000 项并置 `truncated=true`。
- `path` 不存在、不是目录、或 ref 无法解析为 tree → 404 `NOT_FOUND`。
- 默认分支不存在（空仓库）→ 404 `NOT_FOUND`。

### 3.5 `GET /api/v1/repositories/{id}/blobs/{oid}`

```json
{"oid":"<40 hex>","size":42,"encoding":"base64","content":"IyBoZWxsbwo="}
```

- 对象不存在 → 404；对象存在但不是 blob → 400 `INVALID_ARGUMENT`。
- `size` 超过 2 MiB → 413 `PAYLOAD_TOO_LARGE`（先 `git cat-file -s` 判大小，再读内容）。
- `encoding` 恒为 `base64`，客户端自行解码。

### 3.6 `GET /api/v1/repositories/{id}/diff?base=&head=`

```json
{
  "base":{"ref":"refs/heads/main","oid":"<commit oid>"},
  "head":{"ref":"refs/heads/feature","oid":"<commit oid>"},
  "stats":{"files_changed":2,"insertions":3,"deletions":1},
  "files":[{"path":"c.txt","old_path":null,"status":"modified",
            "insertions":1,"deletions":0,"binary":false}],
  "patch":"diff --git a/c.txt b/c.txt\n..."
}
```

- `base`、`head` 都必填，口径同 3.2；缺失 400，任一不存在 409 `REF_NOT_FOUND`。
- 语义是两点比较 `git diff <base> <head>`（不是 merge-base 三点）。
- `files` 与 `stats` 来自 `--name-status -z` 与 `--numstat -z` 两份输出按序合并。
- `patch` 为统一 diff 文本；超过 5 MiB 时 503 `PROCESS_OUTPUT_LIMIT`（不返回部分 patch）。
- 无差异时 `files` 为空、`stats` 全 0、`patch` 为空串。

## 4. 数据模型

无迁移、无新表、无新列。本片只读 Git 磁盘对象与既有 `repository_repositories` 行。

## 5. 实现清单（仅改这些文件）

### 5.1 `src/contracts/models.hpp`

新增 DTO：`GitRef`、`GitCommit`、`CommitPage`、`GitFileChange`、`CommitDetail`、`TreeEntry`、`TreeListing`、`BlobContent`、`DiffResult`。字段与 §3 一一对应；时间统一 `std::int64_t` 毫秒（与现有 DTO 一致，序列化时 `FormatTime`）。

### 5.2 `src/platform/crypto.hpp` / `crypto.cpp`

新增 `std::string Base64Encode(std::string_view)`（标准 base64、带 `=` 填充），供 blob 响应使用。

### 5.3 `src/repository/git.hpp` / `git.cpp`

新增公有方法（全部 `const Repository&` 入参，不碰 Store/DB）：

- `std::vector<GitRef> ListRefs(const Repository&)`
- `CommitPage ListCommits(const Repository&, const std::optional<std::string>& ref, int limit, std::int64_t offset)`
- `CommitDetail GetCommit(const Repository&, const std::string& oid)`
- `TreeListing GetTree(const Repository&, const std::optional<std::string>& ref, const std::string& path)`
- `BlobContent GetBlob(const Repository&, const std::string& oid)`
- `DiffResult GetDiff(const Repository&, const std::string& base, const std::string& head)`

内部私有辅助：

- `std::string ResolveRef(const Repository&, const std::optional<std::string>& ref, const char* peel)`：校验 ref 语法（`check-ref-format`）、`rev-parse --verify --quiet <ref>^{peel}`；返回 40 位 oid。默认分支缺失时返回空串由调用方决定语义。
- `void ValidatePath(const std::string& path)`：段校验，非法 400。
- `platform::ProcessResult RunGit(const Repository&, std::vector<std::string> args, std::size_t limit, std::chrono::milliseconds timeout)`。
- `std::vector<GitFileChange> ParseChanges(const std::string& name_status_z, const std::string& numstat_z)`：按序合并两份 `-z` 输出，长度不一致 503 `GIT_STORAGE_ERROR`。

要点：

- `Available()` 为假一律 503 `GIT_UNAVAILABLE`；不检测 git 可用性之外的环境。
- `for-each-ref` 输出 4 MiB、`log`/`ls-tree` 2 MiB、`show --patch` 5 MiB、`cat-file` 2 MiB；超时 30 秒。
- `git log` 用 `--format=%H%x00%P%x00%an%x00%ae%x00%at%x00%cn%x00%ce%x00%ct%x00%s`，一条提交一行；`%at`/`%ct` 转毫秒。
- `git show -s --format=<同上 8 字段 + %n%s + %n%B>` 取详情；`diff-tree --root --no-commit-id -r -M -z --name-status|--numstat` 取文件变更。
- `ls-tree -l -z <tree>` 解析 `<mode> <type> <oid> <size>\t<name>\0`，`size` 为 `-` 时置空。
- 不持 `MutationMutex`（只读，不需要与 push 串行）；不修改 `git_operations`。

### 5.4 `src/app/application.hpp` / `application.cpp`

新增六个用例，全部 `Impl::Authenticate` → `repositories.Find`（缺失/`provisioning` → 404）→ `RequireAccess(actor, project_id, "repository.read")` → 委托 `GitService`：

- `std::vector<GitRef> ListRepositoryRefs(const std::string& token, const std::string& id)`
- `CommitPage ListRepositoryCommits(const std::string& token, const std::string& id, const std::optional<std::string>& ref, int limit, std::int64_t offset)`
- `CommitDetail GetRepositoryCommit(const std::string& token, const std::string& id, const std::string& oid)`
- `TreeListing GetRepositoryTree(const std::string& token, const std::string& id, const std::optional<std::string>& ref, const std::string& path)`
- `BlobContent GetRepositoryBlob(const std::string& token, const std::string& id, const std::string& oid)`
- `DiffResult GetRepositoryDiff(const std::string& token, const std::string& id, const std::string& base, const std::string& head)`

参数校验在应用层：`ValidateId(id)`、OID 40 位十六进制（400）、`limit` 1—100（400）、`offset` 0—1000000（400）。

### 5.5 `src/transport/server.cpp`

在 `parts.size() == 5/6 && resource == "repositories"` 区块内新增只读 GET 分支：

- `parts[4]=="refs"`（size 5）
- `parts[4]=="commits"`（size 5）与 `parts.size()==6 && parts[4]=="commits"`
- `parts[4]=="tree"`（size 5）
- `parts.size()==6 && parts[4]=="blobs"`
- `parts[4]=="diff"`（size 5）

新增序列化器 `GitRefJson`、`GitCommitJson`、`CommitDetailJson`、`TreeEntryJson`、`FileChangeJson`、`BlobJson`、`DiffJson`。新增 `QueryParams(request, {允许名})`：未知参数 400，重复参数 400。

### 5.6 `api/openapi.json`

- 新增 6 个 path（`/refs`、`/commits`、`/commits/{oid}`、`/tree`、`/blobs/{oid}`、`/diff`），全部 `get`，tag `Repositories`，`default` → `Error`。
- 新增参数：`Oid`（path，40 hex pattern）、`GitRefQuery`、`GitPathQuery`、`CommitLimit`、`CommitOffset`、`DiffBase`、`DiffHead`。
- 新增 schema：`GitRef`、`GitCommit`、`CommitPage`、`CommitDetail`、`CommitStats`、`GitFileChange`、`TreeEntry`、`TreeListing`、`BlobContent`、`DiffResult`、`GitDiffSide`。
- `info.version` 升到 `0.4.0`；`tag` 描述补“只读历史浏览”。

### 5.7 文档

- `docs/15-接口实施契约.md`：§2 新增“仓库只读历史”小节（ref/path 口径、错误码、上限、无副作用）；§3 删除“分支/提交 REST API”相关未实现条目中的对应部分。
- `docs/13-开发路线与验收.md`：把本片标记为已完成能力（如涉及）。
- `docs/wiki/09-传输层与HTTP接口.md`：路由表补 6 条。
- `docs/wiki/13-Git仓库托管.md`：新增“只读历史 API”小节（命令映射、解析格式、上限）。
- `docs/wiki/10-构建运行与运维.md`：补只读浏览的限额说明（如适用）。
- `docs/wiki/11-测试与验收.md`：用例计数与新增用例说明。
- `HANDOFF.md`：§0/§2/§3/§4/§6/§7 同步（OpenAPI 0.4.0、32 path、新端点、测试计数）。

## 6. 测试计划

### 6.1 `tests/core_tests.cpp` 新增 `TestRepositoryReadOnlyHistory()`

用 `SeedRevision` 改造或新增 `SeedHistory(bare)`（写 3 个提交：初始文件、修改、重命名）后断言：

1. `ListRefs`：空仓库为空；写入 `refs/heads/main`/`refs/tags/v1` 后返回 2 条且 `type` 正确。
2. `ListCommits`：默认分支返回全部提交且倒序；`offset=1` 时 `next_offset` 语义正确；`limit` 越界 400；显式不存在的 ref → 409 `REF_NOT_FOUND`；非法 ref（`refs/heads/../x`）→ 400。
3. `GetCommit`：`stats.files_changed` 与 `files` 数量一致；重命名条目有 `old_path`；非法 OID 400；不存在 OID 404。
4. `GetTree`：根目录含 blob 与 tree；子目录 `path` 生效；`path` 为文件 → 404；`../x` → 400；空仓库 → 404。
5. `GetBlob`：内容 base64 解码后与写入一致；tree oid → 400。
6. `GetDiff`：两个提交之间 `files`/`stats` 与 `patch` 非空；相同 ref 的 diff 为空。
7. 权限与可见性：Viewer 可读；无授权用户 404；归档仓库仍可读；删除后 404。

### 6.2 `tests/http_e2e.py` 新增 `test_16_readonly_history()`

真实 clone → 两次 commit + push → 断言：

- `refs` 返回 `refs/heads/main`；`commits` 默认 30 条、`next_offset` 为 null；`limit=1` 时 `next_offset==1`。
- `commits/{oid}` 的 `stats` 与 `files`；`tree` 根与子目录；`blobs/{oid}` 解码校验；`diff` 的 `stats`/`patch`。
- 错误路径：`ref=refs/heads/nope` → 409；`path=../x` → 400；`oid` 非 40 hex → 400；bob（无授权）→ 404。
- 所有新路由由 `request(..., declared=True)` 自动对照 OpenAPI，因此 OpenAPI 必须先落。

## 7. 验收与验证命令

全部在 WSL `d:\hub` 执行：

```
cmake --build --preset linux-debug && ctest --preset linux-debug --output-on-failure
cmake --build --preset linux-release && ctest --preset linux-release --output-on-failure
cmake --build out/build/core-asan && ctest --test-dir out/build/core-asan
```

验收标准：

1. Debug/Release 的 `hub-core` 与 `hub-http` 全绿，ASAN core 无告警。
2. 六个端点都能在真实仓库上返回正确数据，错误路径返回 §3 规定的状态码与 code。
3. OpenAPI、docs/15、wiki/09/10/11/13、HANDOFF 与代码同批更新。
4. 全程只读：无 schema 迁移、无写库、无 git 写命令。

## 8. 明确不做

- 不做写操作：`CommitChanges`、分支/标签创建删除、合并、cherry-pick。
- 不做 Git LFS、submodule 递归展开、`refs/notes`/`refs/remotes`。
- 不做搜索、grep、blame、compare 三点 diff。
- 不做流式/range 读取，blob 一律整体 base64。
- 不做缓存；每次请求实时调用 git。
- 不做 CLI（下一片）。
- 不创建 git 提交。

## 9. 审批

批准本规格后按 `tasks.md` 顺序执行；如需调整 `ref` 默认行为、错误码（如把 `REF_NOT_FOUND` 改为 404）或上限值，请在本节提出。
