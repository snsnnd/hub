# 仓库只读历史 API — 任务清单（Tasks）

规格：[spec.md](spec.md)
执行顺序固定为“先契约后代码”，每步完成即自检，不跨步提前改代码。

## T1 契约先行：OpenAPI

- [x] `api/openapi.json`：新增 6 个 path、7 个参数、11 个 schema；`info.version` → `0.4.0`。
- 自检：`python -c "import json;json.load(open('api/openapi.json'))"`；每个 operation 有 `tags`/`responses`；`default` 指向 `Error`。

## T2 契约先行：接口实施契约

- [x] `docs/15-接口实施契约.md` §2 新增只读历史小节；§3 调整未实现条目。
- 自检：错误码、限额、ref/path 口径与 spec §3 逐条一致。

## T3 DTO 与平台工具

- [x] `src/contracts/models.hpp`：新增 9 个只读 DTO。
- [x] `src/platform/crypto.hpp/.cpp`：新增 `Base64Encode`。
- 自检：`Base64Encode("hello")=="aGVsbG8="`（由 core 测试覆盖）。

## T4 Git 服务层

- [x] `src/repository/git.hpp/.cpp`：新增 `ListRefs`/`ListCommits`/`GetCommit`/`GetTree`/`GetBlob`/`GetDiff` 与私有 `ResolveRef`/`ValidatePath`/`RunGit`/`ParseChanges`。
- 自检：只读，不加 `MutationMutex`；参数校验在进入 git 之前完成。

## T5 应用层用例

- [x] `src/app/application.hpp/.cpp`：新增 6 个用例（鉴权 + 404 口径 + 参数校验）。
- 自检：`repository.read` 统一；`provisioning`/已删除 404；`archived` 可读。

## T6 传输层路由与序列化

- [x] `src/transport/server.cpp`：6 个 GET 分支 + 序列化器 + `QueryParams`。
- 自检：未知查询参数 400；非 UUID 400；OID 格式 400。

## T7 核心测试

- [x] `tests/core_tests.cpp`：新增 `TestRepositoryReadOnlyHistory()` 并注册；覆盖 spec §6.1 的 1—7。
- 自检：Debug 下 `ctest -R hub-core` 通过。

## T8 HTTP 端到端测试

- [x] `tests/http_e2e.py`：新增 `test_16_readonly_history()`。
- 自检：新路由全部通过 OpenAPI 校验；错误路径状态码正确。

## T9 文档同步

- [x] `docs/wiki/09`、`13`、`10`、`11`、`HANDOFF.md` 与代码同批更新。
- 自检：路由表、限额、测试计数与实现一致。

## T10 全量验证

- [x] `cmake --build --preset linux-debug && ctest --preset linux-debug --output-on-failure`
- [x] `cmake --build --preset linux-release && ctest --preset linux-release --output-on-failure`
- [x] `cmake --build out/build/core-asan && ctest --test-dir out/build/core-asan`

## 完成定义（DoD）

1. T10 三条命令全绿，无新增警告。
2. 六个端点在真实仓库上有 core + HTTP 双份证据。
3. 文档与 OpenAPI 无遗漏，且没有创建 git 提交。
