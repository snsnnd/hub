import React from 'react';
import { useQuery } from '@tanstack/react-query';
import { sshApi, systemApi } from '../../api/endpoints';
import { CopyButton, ErrorAlert, LoadingBlock, StatusBadge } from '../../components/ui';

export function AdminSystemPage() {
  const readyQuery = useQuery({
    queryKey: ['system-ready'],
    queryFn: () => systemApi.readiness(),
  });
  const caQuery = useQuery({
    queryKey: ['ssh-ca'],
    queryFn: () => sshApi.getCa(),
  });
  const metricsQuery = useQuery({
    queryKey: ['system-metrics'],
    queryFn: () => systemApi.metrics(),
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] bg-white">
        <h1 className="text-[15px] font-semibold text-[#161615]">系统健康与 SSH CA</h1>
      </div>

      <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
        {/* Left: Readiness + SSH CA (5 cols) */}
        <aside className="lg:col-span-5 lg:border-r border-[#E8E8E5] bg-[#F7F7F6]/60 p-6 space-y-6">
          <div className="space-y-3">
            <div className="text-xs font-semibold text-[#161615]">就绪自检 (/health/ready)</div>
            <ErrorAlert error={readyQuery.error} />
            {readyQuery.isLoading ? (
              <LoadingBlock />
            ) : readyQuery.data ? (
              <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl bg-white">
                {Object.entries(readyQuery.data).map(([k, v]) => (
                  <div key={k} className="px-3.5 py-2 flex items-center justify-between text-xs font-mono">
                    <span className="text-[#52524E]">{k}</span>
                    <StatusBadge state={v === true || v === 'ok' || v === 'ready' ? 'ready' : String(v)} />
                  </div>
                ))}
              </div>
            ) : null}
          </div>

          <div className="border-t border-[#E8E8E5] pt-5 space-y-3">
            <div className="flex items-center justify-between gap-2">
              <div className="text-xs font-semibold text-[#161615]">SSH User CA 公钥</div>
              {caQuery.data && <CopyButton text={caQuery.data.public_key} label="复制公钥" />}
            </div>
            <p className="text-[11px] text-[#8A8A84] leading-relaxed">
              写入目标服务器 TrustedUserCAKeys 后即可信任 Hub 签发的 Ed25519 短期证书。
            </p>
            <ErrorAlert error={caQuery.error} />
            {caQuery.data && (
              <div className="space-y-2">
                <div className="text-[11px] font-mono text-[#52524E] truncate">
                  指纹：{caQuery.data.fingerprint}
                </div>
                <pre className="p-3 bg-[#161615] text-[#86EFAC] rounded-xl text-[11px] font-mono overflow-x-auto break-all whitespace-pre-wrap">
                  {caQuery.data.public_key}
                </pre>
              </div>
            )}
          </div>
        </aside>

        {/* Right: Prometheus Metrics (7 cols) */}
        <section className="lg:col-span-7 p-6 bg-white flex flex-col min-h-0 space-y-3">
          <div className="flex items-center justify-between">
            <h2 className="text-xs font-semibold text-[#161615]">Prometheus 指标 (/metrics)</h2>
            {metricsQuery.data && <CopyButton text={metricsQuery.data} label="复制" />}
          </div>
          <ErrorAlert error={metricsQuery.error} />
          {metricsQuery.isLoading ? (
            <LoadingBlock />
          ) : metricsQuery.data ? (
            <pre className="flex-1 p-4 bg-[#161615] text-[#E8E8E5] rounded-xl text-xs font-mono overflow-auto max-h-[640px] leading-5">
              {metricsQuery.data}
            </pre>
          ) : null}
        </section>
      </div>
    </div>
  );
}
