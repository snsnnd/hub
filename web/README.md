# Hub Web 前端 (`web/`)

基于 React 18 + TypeScript + Vite + TanStack Query + Tailwind CSS 构建的 Hub 私网研发平台 Web 前端，完整对接 `api/openapi.json`（v0.11.0 / Schema 16）。

## 快速启动（开发模式）

1. 先启动 Hub 后端（默认监听 `http://127.0.0.1:8080`）。
2. 在 `web/` 目录下安装依赖并启动开发服务器（已通过 `vite.config.ts` 自动代理 `/api`、`/git`、`/health`、`/metrics`，无需后端配置 CORS）：

```bash
cd web
npm install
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

生成的静态文件位于 `web/dist/`。参考同目录下的 `nginx.conf.example` 配置 Nginx 同源反向代理（注意保留 `client_max_body_size 128m` 以支持大 Git Pack 与 100 MiB 附件上传）。
