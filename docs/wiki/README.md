# Hub Code Wiki

本 Wiki 面向需要读懂、修改或运维本仓库的工程师与 Agent，描述**当前代码真实实现**（v0.5.0 后端切片），并显式区分“已实现”与 `docs/00–13`、`docs/15 §4` 中的规划内容。

| 项目 | 值 |
|---|---|
| 适用版本 | `Hub 0.5.0`（OpenAPI 0.10.0，schema 15） |
| 代码真相源 | `src/`、`apps/`、`tests/`、`api/openapi.json`、`CMakeLists.txt` |
| 最后核对 | 2026-12-07，schema 15 增加环境、发布快照、部署/回滚/对账/健康检查；本轮验证结果见 Wiki 11；Windows 未验证 |
| 维护责任 | 修改 `src/`、`apps/`、`api/`、`CMakeLists.txt` 的工程师须同步更新对应章节 |
| 适用范围 | 单团队、单节点、私网；Windows/MSVC 尚未实测 |

## 1. 一句话理解

Hub 是一个用 C++20 编写的**私网研发平台**（模块化单体）：Drogon 提供 HTTP JSON API，SQLite（WAL）保存元数据，OpenSSL 提供密码、令牌与 SHA-256 能力。当前可运行闭环包括本地人类账号生命周期、团队和成员、五种工程角色、个人/团队权限并集、工程元数据管理、基于官方 `git-http-backend` 的真实 Git 仓库托管（clone/fetch/push）、仓库只读历史浏览、批量文件提交与知识库（Markdown 索引 + 中文字面检索）、本地附件与对象存储（multipart 上传、下载、软删除）、受限 Agent 仓库写入与 Job owner API、持久构建 Job/Runner、不可变发布快照以及环境部署/回滚/unknown 对账/argv 健康检查，以及覆盖以上能力的在线命令行 `hub-cli`（部署命令尚未加入）。PR/评审、Agent 附件/平台管理、任意 shell/主机/凭据注入和部署自动重试仍**未实现**。

## 2. 文档地图

象限说明：**Tutorial** 学习导向、**How-to** 任务导向、**Reference** 信息查询、**Explanation** 理解导向。

| 文档 | 象限 | 内容 | 主要读者 |
|---|---|---|---|
| [01-项目概览](01-项目概览.md) | Explanation | 定位、已实现/未实现边界、技术栈、关键参数 | 所有人 |
| [02-架构总览](02-架构总览.md) | Explanation | 分层、依赖方向、请求生命周期、线程与事务模型、设计决策 | 新人、架构评审 |
| [03-代码结构与构建](03-代码结构与构建.md) | Reference | 目录、CMake 目标、依赖图、编译选项、测试注册 | 构建/CI 维护者 |
| [04-数据模型与持久化](04-数据模型与持久化.md) | Reference | 表结构、索引、迁移、事务边界、outbox、CAS、游标 | 后端开发、DBA |
| [05-平台层](05-平台层-platform.md) | Reference | `Database`/`Statement`/`InstanceLock`/`crypto` API | 后端开发 |
| [06-身份与权限模块](06-身份与权限模块.md) | Reference | `identity::Store`、登录/会话/授权、权限矩阵 | 后端开发、安全评审 |
| [07-工程模块](07-工程模块.md) | Reference | `project::Store`、游标分页、版本 CAS | 后端开发 |
| [13-Git 仓库托管](13-Git仓库托管.md) | Explanation + Reference | Repository 生命周期、Smart HTTP、权限、hook、操作恢复 | 后端开发、运维 |
| [08-应用用例层](08-应用用例层.md) | Reference | `Application` 全部用例、校验规则、事务与错误 | 后端开发 |
| [09-传输层与HTTP接口](09-传输层与HTTP接口.md) | Reference | 路由表、请求校验、错误封套、端点契约 | 前端、Agent 接入方 |
| [10-构建运行与运维](10-构建运行与运维.md) | How-to | 构建、初始化、启动、健康检查、排障 | 使用者、运维 |
| [11-测试与验收](11-测试与验收.md) | Reference | 三套测试的用例与契约覆盖、如何新增测试 | 测试、评审者 |
| [12-开发指南与扩展点](12-开发指南与扩展点.md) | How-to | 代码约定、新增端点/模块/迁移的步骤、技术债 | 贡献者 |
| [14-CLI 命令行](14-CLI命令行.md) | Reference + How-to | `hub-cli` 命令表、凭据、输出、退出码、测试 | 使用者、脚本/Agent 接入方 |
| [15-知识库索引与检索](15-知识库索引与检索.md) | Explanation + Reference | 知识目录配置、`CommitChanges`、索引重建与检索、测试证据 | 后端开发、接入方 |
| [16-附件与对象存储](16-附件与对象存储.md) | Explanation + Reference | multipart 上传、对象目录、下载头、软删除与清理、测试证据 | 后端开发、接入方 |
| [接手文档（HANDOFF.md）](../../HANDOFF.md) | Explanation + How-to | 现状、验证结论、风险、代码地图、后续规划 | 新接手的 Agent/工程师 |
| [设计文档索引](../00-文档索引与范围.md) | Explanation | 设计意图、边界、决策记录与路线 | 想了解“为什么这样设计”时 |

**推荐阅读路线**

- 首次接触：01 → 02 → 10（跑起来）→ 09（发请求）→ 14（用 CLI）
- 改业务：02 → 04 → 08 → 12
- 改接口：09 → `api/openapi.json` → 11
- 运维排障：10 → 04（数据目录与锁）→ 05（错误映射）
- 接入 Git：13 → 09（路由与认证）→ 10（部署 `hub-hook` 与 git 依赖）

## 3. 与设计文档的分工

本 Wiki 只写“代码现在是什么样”，设计意图、边界、路线与维护规则全部在 [文档索引](../00-文档索引与范围.md) 的“文档分工与维护规则”一节，不在此重复。

- 读到与本 Wiki 冲突的内容时：以 `src/`、`apps/`、`api/openapi.json`、`CMakeLists.txt` 为准，并同一变更内修正本 Wiki。
- 本 Wiki 不复述接口字段（引用 OpenAPI）、不复述完整 DDL（引用迁移代码），只做导航、解释与关联。
- 规划内容一律链接到 `docs/00—15`，不得在本 Wiki 里写成“已实现”。

## 4. 本 Wiki 的更新触发

新增/删除端点、修改校验或错误码、新增数据库迁移、修改线程/队列/限额、替换依赖、测试套件变化时，同一变更内更新对应章节；里程碑发布时整体复核并更新“最后核对”日期。归档时直接删除被替代章节，不留“旧版本说明”。

## 5. 快速命令

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug
ctest --preset linux-debug
out/build/linux-debug/hub-admin init --data-dir ./data --username admin --password-stdin
out/build/linux-debug/hub-server --data-dir ./data --host 127.0.0.1 --port 8080
out/build/linux-debug/hub-cli auth login --server http://127.0.0.1:8080 \
  --username admin --password-stdin
```

Windows 使用 `windows-msvc-debug` 预设，细节与 PowerShell 写法见 [10-构建运行与运维](10-构建运行与运维.md)。

## 6. 术语

| 术语 | 含义 |
|---|---|
| 工程（Project） | 项目容器，包含元数据与下属仓库 |
| 仓库（Repository） | 工程下的 Git bare 仓库，已实现创建/列出/读取与 Smart HTTP |
| 工程部署 | 平台业务功能：构建/发布/健康检查/回滚，**尚未实现** |
| 平台安装 | 安装 Hub 自身，不属于“工程部署” |
| 切片（slice） | 可独立构建、测试、验收的最小交付范围 |
| CAS | Compare-And-Swap，用 `version` 条件更新防止覆盖 |
| outbox | 与业务写入同事务的事件表，供后续消费者投递 |
| Readiness | `/health/ready` 的就绪判定：数据库、FTS5、管理员已初始化，并报告 Git 可用性 |
