# Hub Web 前端 (`web/`)

基于 React 18 + TypeScript + Vite + TanStack Query + Tailwind CSS 构建的 Hub 私网研发平台 Web 前端，面向 `api/openapi.json`（v0.12.0 / Schema 17）。提供工程、仓库、代码/知识库、附件、Job/发布/部署、SSH 与管理员工作台；不是所有 API 操作的完整替代品。

需要 Node.js 22.12+（本轮验证使用 Node.js 24）和 npm；不需要安装全局前端工具。

## 快速启动（开发模式）

1. 先启动 Hub 后端（默认监听 `http://127.0.0.1:8080`）。
2. 在 `web/` 目录下安装依赖并启动开发服务器（已通过 `vite.config.ts` 自动代理 `/api`、`/git`、`/health`、`/metrics`，无需后端配置 CORS）：

```bash
cd web
npm ci
npm run dev
```

如果后端监听在其他地址，可通过环境变量指定：

```bash
HUB_BACKEND_URL=http://127.0.0.1:9000 npm run dev
```

## 生产构建与部署

```bash
npm run build
```

生成的静态文件位于 `web/dist/`，由 Nginx 等静态服务器托管，**不会自动嵌入 `hub-server`**。参考同目录下的 `nginx.conf.example` 配置同源反向代理（保留 `client_max_body_size 128m` 以支持大 Git Pack 与 100 MiB 旧版附件上传）。生产使用 HTTPS；开发服务器默认只监听 `127.0.0.1:5173`。

## 验证

```bash
npm test
npm run typecheck
npm run build
npm audit
```

## 分片上传与边界

- 单文件最大 512 MiB，客户端每片 4 MiB，服务端每片最多 8 MiB；小文件保留 multipart 路径（单文件 100 MiB、请求 128 MiB）。
- schema 17 的会话绑定发起用户/Service Account、仓库、文件名、类型与声明大小，每次请求重核当前权限；其他身份（包括管理员）不能接管上传会话。Agent 使用独立 `attachment.write` scope 与显式仓库限制。
- 分片必须从已持久化的精确偏移追加，重复/重叠分片返回 409；网络响应丢失后客户端先查询偏移再继续。重启时丢弃尚未提交偏移的磁盘尾部。
- 会话闲置 24 小时到期；启动时及每次初始化新会话前回收过期临时文件。每身份最多 8 会话/2 GiB 声明容量，每仓库 4 GiB，全局 128 会话/8 GiB；达到限制返回 429。这是**暂存容量**限制，不是已发布附件的总存储配额。
- 断点续传的本地键使用逐块 SHA-256 内容指纹，不能仅凭同名、大小和修改时间拼接不同文件。Web Crypto 需要 HTTPS 或 localhost；普通内网 HTTP 仍可上传，但禁用跨次选择的断点恢复。
- 分片请求仍由 Drogon 缓冲/落盘后处理，**不是端到端流式 HTTP 接收**；完成阶段按 64 KiB 流式计算 SHA-256，下载使用文件响应。
- 列表页面目前主要展示默认首页（通常 50 条），尚未为所有页面提供完整翻页控件；不要将首页计数解释为总数。
- 人类登录会话在浏览器 localStorage 中保存；仅从可信同源部署，不应在同一源托管用户上传 HTML。Agent/Runner 凭据只在创建/轮换结果中一次展示，不作为 Web 登录凭据。
