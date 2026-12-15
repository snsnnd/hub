import React, { useMemo, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Plus } from 'lucide-react';
import { jobsApi, releasesApi } from '../../api/endpoints';
import { useRepoContext } from '../repositories/RepoLayout';
import {
  Button,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  StatusBadge,
  formatBytes,
  formatTime,
} from '../../components/ui';

export function RepoReleasesPage() {
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [openCreate, setOpenCreate] = useState(false);
  const [buildJobId, setBuildJobId] = useState('');
  const [versionLabel, setVersionLabel] = useState('');

  const releasesQuery = useQuery({
    queryKey: ['repo-releases', repo.id],
    queryFn: () => releasesApi.list(repo.id),
  });

  const jobsQuery = useQuery({
    queryKey: ['repo-jobs', repo.id],
    queryFn: () => jobsApi.list(repo.id),
    enabled: openCreate,
  });

  const releases = releasesQuery.data?.items ?? [];
  const activeRel = useMemo(
    () => releases.find((r) => r.id === selectedId) ?? releases[0] ?? null,
    [releases, selectedId]
  );

  const succeededBuilds = (jobsQuery.data?.items || []).filter(
    (j) => j.kind === 'build' && j.state === 'succeeded'
  );

  const createMutation = useMutation({
    mutationFn: () =>
      releasesApi.create(repo.id, {
        build_job_id: buildJobId.trim(),
        version_label: versionLabel.trim(),
      }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['repo-releases', repo.id] });
      setOpenCreate(false);
      setSelectedId(created.id);
      setBuildJobId('');
      setVersionLabel('');
    },
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">发布版本 (Releases)</h2>
          {releasesQuery.data && (
            <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{releases.length}</span>
          )}
        </div>
        {can('project.manage') && (
          <Button size="sm" onClick={() => setOpenCreate(true)}>
            <Plus className="w-3.5 h-3.5" />
            发布新版本
          </Button>
        )}
      </div>

      {releasesQuery.error && (
        <div className="px-6 pt-4">
          <ErrorAlert error={releasesQuery.error} />
        </div>
      )}

      {releasesQuery.isLoading ? (
        <LoadingBlock />
      ) : releases.length === 0 ? (
        <EmptyState title="暂无发布版本" description="构建成功后可在此创建不可变 Release 供环境部署使用。" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-7 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">版本标签</th>
                  <th className="py-2 px-3 font-medium">状态</th>
                  <th className="py-2 px-3 font-medium">Commit</th>
                  <th className="py-2 px-3 font-medium">制品数</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">发布时间</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {releases.map((rel) => {
                  const selected = activeRel?.id === rel.id;
                  return (
                    <tr
                      key={rel.id}
                      onClick={() => setSelectedId(rel.id)}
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
                          <span className="font-mono font-medium text-[#161615]">{rel.version_label}</span>
                        </div>
                      </td>
                      <td className="py-2.5 px-3">
                        <StatusBadge state={rel.state} />
                      </td>
                      <td className="py-2.5 px-3 font-mono text-xs text-[#52524E]">{rel.commit_oid.slice(0, 8)}</td>
                      <td className="py-2.5 px-3 font-mono text-xs text-[#8A8A84] tabular-nums">
                        {rel.artifacts.length}
                      </td>
                      <td className="py-2.5 pl-3 pr-6 text-right font-mono text-xs text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(rel.created_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-5 bg-[#F7F7F6]/60 p-6 space-y-5 overflow-y-auto">
            {activeRel && (
              <>
                <div className="flex items-center justify-between gap-2">
                  <h3 className="text-base font-mono font-semibold text-[#161615]">{activeRel.version_label}</h3>
                  <StatusBadge state={activeRel.state} />
                </div>

                <div className="border-t border-[#E8E8E5] pt-4 space-y-2 text-[11px] font-mono text-[#52524E]">
                  <div className="space-y-1">
                    <div className="text-[#8A8A84]">Release ID</div>
                    <div className="flex items-center justify-between gap-2 px-2.5 py-1.5 bg-white border border-[#E8E8E5] rounded-xl">
                      <code className="truncate text-[#161615]">{activeRel.id}</code>
                      <CopyButton text={activeRel.id} label="复制" />
                    </div>
                  </div>
                  <div className="flex justify-between gap-2 pt-1">
                    <span className="text-[#8A8A84]">Commit</span>
                    <span>{activeRel.commit_oid.slice(0, 12)}</span>
                  </div>
                  <div className="flex justify-between gap-2">
                    <span className="text-[#8A8A84]">Build Job</span>
                    <span className="truncate max-w-[200px]">{activeRel.build_job_id}</span>
                  </div>
                </div>

                <div className="border-t border-[#E8E8E5] pt-4 space-y-2">
                  <div className="text-[11px] font-medium text-[#8A8A84]">
                    制品清单 ({activeRel.artifacts.length})
                  </div>
                  {activeRel.artifacts.length === 0 ? (
                    <div className="text-xs text-[#8A8A84]">无附带制品</div>
                  ) : (
                    <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl bg-white">
                      {activeRel.artifacts.map((a) => (
                        <div key={a.artifact_id} className="px-3 py-2 text-xs font-mono">
                          <div className="text-[#161615] truncate">{a.name}</div>
                          <div className="text-[11px] text-[#8A8A84] tabular-nums mt-0.5">
                            {formatBytes(a.size)} · {a.sha256.slice(0, 16)}…
                          </div>
                        </div>
                      ))}
                    </div>
                  )}
                </div>
              </>
            )}
          </aside>
        </div>
      )}

      <Modal open={openCreate} title="从构建 Job 发布版本" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">版本标签 (Version Label)</label>
            <input
              required
              value={versionLabel}
              onChange={(e) => setVersionLabel(e.target.value)}
              placeholder="v1.0.0"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">选择已成功的构建 Job</label>
            {succeededBuilds.length > 0 ? (
              <select
                required
                value={buildJobId}
                onChange={(e) => setBuildJobId(e.target.value)}
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-xs font-mono bg-white focus:outline-none focus:border-[#0B63CE]"
              >
                <option value="">-- 请选择 --</option>
                {succeededBuilds.map((j) => (
                  <option key={j.id} value={j.id}>
                    {j.id} ({j.commit_oid.slice(0, 8)} · {formatTime(j.created_at)})
                  </option>
                ))}
              </select>
            ) : (
              <input
                required
                value={buildJobId}
                onChange={(e) => setBuildJobId(e.target.value)}
                placeholder="输入 Succeeded Build Job UUID"
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
              />
            )}
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              {createMutation.isPending ? '发布中...' : '创建 Release'}
            </Button>
          </div>
        </form>
      </Modal>
    </div>
  );
}
