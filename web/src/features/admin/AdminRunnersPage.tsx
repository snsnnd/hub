import React, { useMemo, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Archive, Plus, RefreshCw, Trash2 } from 'lucide-react';
import { adminApi } from '../../api/endpoints';
import type { JobRunner } from '../../api/types';
import {
  Badge,
  Button,
  CopyButton,
  ConfirmDialog,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  OneTimeSecretDialog,
  StatusBadge,
  formatTime,
} from '../../components/ui';

function parseLabels(input: string): Record<string, string> {
  const labels: Record<string, string> = {};
  for (const item of input.split(',').map((value) => value.trim()).filter(Boolean)) {
    const separator = item.indexOf('=');
    if (separator <= 0 || separator === item.length - 1) {
      throw new Error('Labels 必须使用 key=value 格式');
    }
    labels[item.slice(0, separator).trim()] = item.slice(separator + 1).trim();
  }
  return labels;
}

export function AdminRunnersPage() {
  const qc = useQueryClient();
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [openCreate, setOpenCreate] = useState(false);
  const [name, setName] = useState('');
  const [platform, setPlatform] = useState('linux/amd64');
  const [labelsInput, setLabelsInput] = useState('');
  const [secretToken, setSecretToken] = useState<string | null>(null);
  const [purgeTarget, setPurgeTarget] = useState<JobRunner | null>(null);

  const { data, isLoading, error } = useQuery({
    queryKey: ['admin-runners'],
    queryFn: () => adminApi.listRunners(),
  });

  const runners = data?.items ?? [];
  const activeRunner = useMemo(
    () => runners.find((r) => r.id === selectedId) ?? runners[0] ?? null,
    [runners, selectedId]
  );

  const createMutation = useMutation({
    mutationFn: () =>
      adminApi.createRunner({
        name: name.trim(),
        platform: platform.trim() || undefined,
        labels: parseLabels(labelsInput),
      }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['admin-runners'] });
      setOpenCreate(false);
      setSelectedId(created.id);
      setName('');
      setSecretToken(created.access_token);
    },
  });

  const updateStatusMutation = useMutation({
    mutationFn: ({ r, status }: { r: JobRunner; status: 'ready' | 'draining' | 'disabled' }) =>
      adminApi.updateRunner(r.id, r.version, { status }),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['admin-runners'] }),
  });

  const purgeMutation = useMutation({
    mutationFn: (runner: JobRunner) => adminApi.permanentDeleteRunner(runner.id),
    onSuccess: () => {
      setPurgeTarget(null); setSelectedId(null);
      void qc.invalidateQueries({ queryKey: ['admin-runners'] });
    },
  });

  const rotateMutation = useMutation({
    mutationFn: (runner: JobRunner) => adminApi.rotateRunnerCredentials(runner.id, runner.version),
    onSuccess: (created) => {
      setSecretToken(created.access_token);
      void qc.invalidateQueries({ queryKey: ['admin-runners'] });
    },
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h1 className="text-[15px] font-semibold text-[#161615]">Runner 节点</h1>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{runners.length}</span>}
        </div>
        <Button size="sm" onClick={() => setOpenCreate(true)}>
          <Plus className="w-3.5 h-3.5" />
          注册 Runner
        </Button>
      </div>

      {(error || updateStatusMutation.error || rotateMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error || updateStatusMutation.error || rotateMutation.error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : runners.length === 0 ? (
        <EmptyState title="暂无已注册 Runner" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-8 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">节点名称</th>
                  <th className="py-2 px-3 font-medium">状态</th>
                  <th className="py-2 px-3 font-medium">平台与标签</th>
                  <th className="py-2 px-3 font-medium">并发</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">最近心跳</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {runners.map((r) => {
                  const selected = activeRunner?.id === r.id;
                  return (
                    <tr
                      key={r.id}
                      onClick={() => setSelectedId(r.id)}
                      className={`cursor-pointer transition-colors ${
                        selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-2.5 pl-6 pr-3">
                        <div className="flex items-center gap-2">
                          <span
                            className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                              selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          <span className="font-medium text-[#161615]">{r.name}</span>
                        </div>
                      </td>
                      <td className="py-2.5 px-3">
                        <StatusBadge state={r.status} />
                      </td>
                      <td className="py-2.5 px-3">
                        <div className="flex flex-wrap gap-1">
                          {r.platform && <Badge tone="blue">{r.platform}</Badge>}
                          {Object.entries(r.labels).map(([key, value]) => (
                            <Badge key={key}>{key}={value}</Badge>
                          ))}
                        </div>
                      </td>
                      <td className="py-2.5 px-3 font-mono text-xs text-[#52524E] tabular-nums">
                        {r.max_concurrency}
                      </td>
                      <td className="py-2.5 pl-3 pr-6 text-right font-mono text-xs text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(r.last_seen_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeRunner && (
              <>
                <div className="space-y-4">
                  <div className="flex items-center justify-between gap-2">
                    <h3 className="text-base font-semibold text-[#161615]">{activeRunner.name}</h3>
                    <StatusBadge state={activeRunner.status} />
                  </div>

                  <div className="border-t border-[#E8E8E5] pt-4 space-y-2 text-[11px] font-mono text-[#52524E]">
                    <div className="space-y-1">
                      <div className="text-[#8A8A84]">Runner ID</div>
                      <div className="flex items-center justify-between gap-2 px-2.5 py-1.5 bg-white border border-[#E8E8E5] rounded-xl">
                        <code className="truncate text-[#161615]">{activeRunner.id}</code>
                        <CopyButton text={activeRunner.id} label="复制" />
                      </div>
                    </div>
                    <div className="flex justify-between gap-2 pt-1">
                      <span className="text-[#8A8A84]">最大并发</span>
                      <span className="tabular-nums">{activeRunner.max_concurrency}</span>
                    </div>
                    <div className="flex justify-between gap-2">
                      <span className="text-[#8A8A84]">最近心跳</span>
                      <span className="tabular-nums">{formatTime(activeRunner.last_seen_at)}</span>
                    </div>
                  </div>

                  <div className="border-t border-[#E8E8E5] pt-4 space-y-3">
                    <div>
                      <label className="block text-[11px] font-medium text-[#8A8A84] mb-1">调度状态</label>
                      <select
                        value={activeRunner.status}
                        onChange={(e) =>
                          updateStatusMutation.mutate({
                            r: activeRunner,
                            status: e.target.value as 'ready' | 'draining' | 'disabled',
                          })
                        }
                        className="w-full h-8 px-2.5 bg-white border border-[#D4D4CF] rounded-xl text-xs font-mono"
                      >
                        <option value="ready">ready</option>
                        <option value="draining">draining</option>
                        <option value="disabled">disabled</option>
                      </select>
                    </div>
                    {activeRunner.status === 'disabled' && (
                      <div className="flex gap-2">
                        <Button size="sm" variant="secondary" className="flex-1" onClick={() => void adminApi.restoreRunner(activeRunner.id, activeRunner.version).then(() => qc.invalidateQueries({ queryKey: ['admin-runners'] }))}>
                          <Archive className="w-3.5 h-3.5" />恢复 Runner
                        </Button>
                        <Button size="sm" variant="danger" onClick={() => setPurgeTarget(activeRunner)}>
                          <Trash2 className="w-3.5 h-3.5" />永久删除
                        </Button>
                      </div>
                    )}
                    <Button
                      size="sm"
                      variant="secondary"
                      className="w-full"
                      onClick={() => rotateMutation.mutate(activeRunner)}
                    >
                      <RefreshCw className="w-3.5 h-3.5" />
                      轮换 Runner 凭据
                    </Button>
                  </div>
                </div>
              </>
            )}
          </aside>
        </div>
      )}

      <Modal open={openCreate} title="注册新 Runner" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Runner 名称</label>
            <input
              required
              value={name}
              onChange={(e) => setName(e.target.value)}
              placeholder="build-node-01"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Platform</label>
            <input
              value={platform}
              onChange={(e) => setPlatform(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Labels（逗号分隔的 key=value）</label>
            <input
              value={labelsInput}
              onChange={(e) => setLabelsInput(e.target.value)}
              placeholder="os=linux, runtime=docker"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <p className="text-xs text-[#52524E]">新 Runner 默认最大并发为 1；可通过 Runner 更新 API 或 CLI 调整。</p>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              注册并签发凭据
            </Button>
          </div>
        </form>
      </Modal>

      <ConfirmDialog
        open={Boolean(purgeTarget)}
        title={`永久删除 Runner：${purgeTarget?.name || ''}`}
        description="永久删除后 Runner 凭据、节点记录和历史绑定无法恢复。"
        confirmText={purgeTarget?.name}
        confirmLabel="确认永久删除"
        isPending={purgeMutation.isPending}
        error={purgeMutation.error}
        onConfirm={() => purgeTarget && purgeMutation.mutate(purgeTarget)}
        onClose={() => setPurgeTarget(null)}
      />

      <OneTimeSecretDialog
        open={Boolean(secretToken)}
        title="Runner 凭据 (hub_runner_*)"
        secret={secretToken || ''}
        onClose={() => setSecretToken(null)}
      />
    </div>
  );
}
