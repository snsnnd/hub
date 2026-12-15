# CLI 命令行客户端 — 任务清单（Tasks）

规格：[spec.md](spec.md)
执行顺序固定为“先契约后代码”，每步完成即自检，不跨步提前改代码。

## T1 契约先行：规格

- [x] `docs/specs/cli/spec.md`：命令表、全局选项、输出与退出码、配置口径、实现清单、测试计划。
- 自检：每条命令都能对应到 `api/openapi.json` 中已存在的 `operationId`；不新增端点。

## T2 骨架与 HTTP 客户端

- [x] `apps/cli_main.cpp`：URL 解析、`drogon::HttpClient` 同步封装、`CliError` 退出码映射、`--help`/`version`。
- 自检：`--help`/`version`/未知命令均不联网；`health` 能打到真实 server。

## T3 配置与认证

- [x] 配置文件定位、`0600` 创建、原子写、令牌过期预检。
- [x] `auth login`/`logout`/`whoami`、`health`。
- 自检：登录后不传 `--token` 可用；登出后返回 3。

## T4 管理运维命令

- [x] `user`（list/create/get/update/delete/reset-password/revoke-sessions）。
- [x] `team`（list/create/get/update/delete、members list/add/remove）。
- [x] `grant`（list/add/remove）。
- 自检：写操作隐式取 `ETag`；`--version` 覆盖时能构造 409。

## T5 浏览查询命令

- [x] `project`（list/create/get/update/capabilities）。
- [x] `repo`（list/create/get/update/archive/restore/delete）。
- [x] `repo refs/commits/commit/tree/blob/diff`，含 base64 解码与 `--output`。
- 自检：表格与 `key: value` 输出可读；`--json` 与服务端响应逐字节一致。

## T6 代码操作

- [x] `git clone/fetch/push`：带凭据临时 URL、`GIT_TERMINAL_PROMPT=0`、clone 后清理 `origin`。
- 自检：`.git/config` 不含令牌；push 后 `repo refs` 反映真实分支。

## T7 CMake 与测试注册

- [x] `CMakeLists.txt`：`hub-cli` 目标（仅链接 `Drogon::Drogon`）、`install`、CTest `hub-cli`。
- [x] `tests/cli_e2e.py`：9 个用例（spec §6），含 OpenAPI schema 校验与真实 Git。
- 自检：`ctest -R hub-cli --output-on-failure` 通过。

## T8 文档同步

- [x] 新增 `docs/wiki/14-CLI命令行.md`；更新 `docs/wiki/README.md` 索引。
- [x] `docs/wiki/01`、`03`（目标与目录）、`10`（使用示例）、`11`（测试计数）。
- [x] `HANDOFF.md` §0/§2/§4/§6/§7/§9/§12/§13 同步。
- 自检：文档中的命令与 `--help` 输出一致；不把未实现能力写成可用。

## T9 全量验证

- [x] `cmake --build --preset linux-debug && ctest --preset linux-debug --output-on-failure`（3/3 通过，138 s）
- [x] `cmake --build --preset linux-release && ctest --preset linux-release --output-on-failure`（3/3 通过，154 s）
- [x] `cmake --build out/build/core-asan && ctest --test-dir out/build/core-asan -R hub-core`（通过，33 s）

## 完成定义（DoD）

1. T9 三条命令全绿，无新增编译警告。
2. CLI 每条命令都有端到端证据（真实 server + 真实 git）。
3. `hub-cli` 不链接 `hub_core`、无本地数据目录选项，配置权限正确。
4. 文档与实现一致，且没有创建 git 提交。
