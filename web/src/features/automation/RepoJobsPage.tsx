import React, { useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Download, Play, Square, Terminal } from 'lucide-react';
import { jobsApi, reposApi } from '../../api/endpoints';
import { downloadAuthorizedFile } from '../../api/client';
import { useRepoContext } from '../repositories/RepoLayout';
import {
  Badge,
  Button,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  StatusBadge,
  formatBytes,
  formatTime,
} from '../../components/ui';

const ACTIVE_STATES = new Set(['queued', 'claimed', 'running']);

export function RepoJobsPage() {
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();

  const [selectedJobId, setSelectedJobId] = useState<string | null>(null);
  const [openCreate, setOpenCreate] = useState(false);
  const [commitOid, setCommitOid] = useState('');
  const [pipelinePath, setPipelinePath] = useState('.hub/pipeline.json');

  const refsQuery = useQuery({
    queryKey: ['repo-refs', repo.id],
    queryFn: () => reposApi.listRefs(repo.id),
  });

  const jobsQuery = useQuery({
    queryKey: ['repo-jobs', repo.id],
    queryFn: () => jobsApi.list(repo.id),
    refetchInterval: (q) =>
      q.state.data?.items.some((j) => ACTIVE_STATES.has(j.state)) ? 3000 : false,
  });

  const detailQuery = useQuery({
    queryKey: ['job-detail', selectedJobId],
    queryFn: () => jobsApi.get(selectedJobId!),
    enabled: Boolean(selectedJobId),
    refetchInterval: (q) => (q.state.data && ACTIVE_STATES.has(q.state.data.state) ? 2500 : false),
  });

  const logsQuery = useQuery({
    queryKey: ['job-logs', selectedJobId],
    queryFn: () => jobsApi.logs(selectedJobId!),
    enabled: Boolean(selectedJobId),
    refetchInterval: () =>
      detailQuery.data && ACTIVE_STATES.has(detailQuery.data.state) ? 2500 : false,
  });

  const artifactsQuery = useQuery({
    queryKey: ['job-artifacts', selectedJobId],
    queryFn: () => jobsApi.artifacts(selectedJobId!),
    enabled: Boolean(selectedJobId),
  });

  const createMutation = useMutation({
    mutationFn: () =>
      jobsApi.create(repo.id, {
        commit_oid: commitOid.trim(),
        pipeline_path: pipelinePath.trim() || undefined,
      }),
    onSuccess: (job) => {
      void qc.invalidateQueries({ queryKey: ['repo-jobs', repo.id] });
      setOpenCreate(false);
      setSelectedJobId(job.id);
    },
  });

  const cancelMutation = useMutation({
    mutationFn: (jobId: string) => jobsApi.cancel(jobId),
    onSuccess: () => {
      void qc.invalidateQueries({ queryKey: ['repo-jobs', repo.id] });
      void qc.invalidateQueries({ queryKey: ['job-detail', selectedJobId] });
    },
  });

  const openTriggerModal = () => {
    const defRef = refsQuery.data?.items.find((r) => r.name === `refs/heads/${repo.default_branch}`);
    if (defRef && !commitOid) setCommitOid(defRef.oid);
    setOpenCreate(true);
  };

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">构建与部署任务</h2>
          {jobsQuery.data && (
            <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{jobsQuery.data.items.length}</span>
          )}
        </div>
        {can('repository.write') && repo.state === 'ready' && (
          <Button size="sm" onClick={openTriggerModal}>
            <Play className="w-3.5 h-3.5" />
            触发构建 Job
          </Button>
        )}
      </div>

      {(jobsQuery.error || cancelMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={jobsQuery.error || cancelMutation.error} />
        </div>
      )}

      {jobsQuery.isLoading ? (
        <LoadingBlock />
      ) : !jobsQuery.data || jobsQuery.data.items.length === 0 ? (
        <EmptyState title="暂无任务记录" description="在仓库中配置 .hub/pipeline.json 后即可触发构建 Job。" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          {/* Left Job List (4 cols) */}
          <div className="lg:col-span-4 lg:border-r border-[#E8E8E5] divide-y divide-[#E8E8E5] overflow-y-auto">
            {jobsQuery.data.items.map((job) => {
              const selected = selectedJobId === job.id;
              return (
                <button
                  key={job.id}
                  onClick={() => setSelectedJobId(job.id)}
                  className={`w-full px-5 py-3 text-left transition-colors ${
                    selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                  }`}
                >
                  <div className="flex items-center justify-between gap-2">
                    <div className="flex items-center gap-2 min-w-0">
                      <Badge tone={job.kind === 'deploy' ? 'blue' : 'slate'}>{job.kind}</Badge>
                      <code className="text-xs font-mono text-[#161615]">{job.commit_oid.slice(0, 8)}</code>
                    </div>
                    <StatusBadge state={job.state} />
                  </div>
                  <div className="text-[11px] text-[#8A8A84] mt-1.5 flex items-center justify-between gap-2">
                    <span className="truncate font-mono">{job.pipeline_path}</span>
                    <span className="font-mono tabular-nums shrink-0">{formatTime(job.created_at)}</span>
                  </div>
                </button>
              );
            })}
          </div>

          {/* Right Log & Artifact Workbench (8 cols) */}
          <section className="lg:col-span-8 p-6 bg-white overflow-y-auto space-y-5">
            {!selectedJobId ? (
              <div className="py-16 text-center text-xs text-[#8A8A84] flex flex-col items-center gap-2">
                <Terminal className="w-5 h-5 text-[#A1A19B]" />
                <span>选择左侧 Job 查看实时日志流与构建制品</span>
              </div>
            ) : detailQuery.isLoading ? (
              <LoadingBlock />
            ) : detailQuery.error ? (
              <ErrorAlert error={detailQuery.error} />
            ) : detailQuery.data ? (
              <>
                <div className="flex items-start justify-between gap-3 border-b border-[#E8E8E5] pb-4">
                  <div>
                    <div className="flex items-center gap-2.5">
                      <StatusBadge state={detailQuery.data.state} />
                      <Badge>{detailQuery.data.kind}</Badge>
                      <span className="text-xs font-mono text-[#8A8A84] tabular-nums">
                        Attempt {detailQuery.data.attempt}/{detailQuery.data.max_attempts}
                      </span>
                    </div>
                    <div className="text-xs font-mono text-[#8A8A84] mt-1.5">
                      {detailQuery.data.id} · {detailQuery.data.commit_oid}
                    </div>
                    {detailQuery.data.error_message && (
                      <div className="text-xs text-[#C81E1E] mt-1">
                        {detailQuery.data.error_code}: {detailQuery.data.error_message}
                      </div>
                    )}
                  </div>
                  {ACTIVE_STATES.has(detailQuery.data.state) && can('repository.write') && (
                    <Button
                      size="sm"
                      variant="danger"
                      disabled={cancelMutation.isPending}
                      onClick={() => cancelMutation.mutate(detailQuery.data.id)}
                    >
                      <Square className="w-3 h-3" />
                      取消任务
                    </Button>
                  )}
                </div>

                {artifactsQuery.data && artifactsQuery.data.items.length > 0 && (
                  <div className="space-y-2">
                    <div className="text-xs font-semibold text-[#161615]">
                      构建制品 ({artifactsQuery.data.items.length})
                    </div>
                    <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl">
                      {artifactsQuery.data.items.map((art) => (
                        <div key={art.id} className="px-3.5 py-2 flex items-center justify-between gap-2 text-xs">
                          <div className="min-w-0">
                            <div className="font-mono font-medium text-[#161615] truncate">{art.name}</div>
                            <div className="text-[#8A8A84] font-mono tabular-nums">
                              {formatBytes(art.size)} · sha256: {art.sha256.slice(0, 12)}…
                            </div>
                          </div>
                          <Button
                            size="sm"
                            variant="secondary"
                            onClick={() => void downloadAuthorizedFile(art.download_url, art.name)}
                          >
                            <Download className="w-3.5 h-3.5" />
                            下载
                          </Button>
                        </div>
                      ))}
                    </div>
                  </div>
                )}

                <div className="space-y-1.5">
                  <div className="text-xs font-semibold text-[#161615]">执行日志</div>
                  <div className="bg-[#161615] text-[#F7F7F6] rounded-xl p-4 font-mono text-xs max-h-[420px] overflow-y-auto space-y-0.5 leading-5">
                    {!logsQuery.data || logsQuery.data.items.length === 0 ? (
                      <div className="text-[#8A8A84]">(暂无日志输出)</div>
                    ) : (
                      logsQuery.data.items.map((line) => (
                        <div
                          key={line.sequence}
                          className={line.stream === 'stderr' ? 'text-[#FCD34D]' : 'text-[#E8E8E5]'}
                        >
                          <span className="text-[#8A8A84] select-none mr-2 tabular-nums">[{line.sequence}]</span>
                          <span className="whitespace-pre-wrap break-all">{line.text}</span>
                        </div>
                      ))
                    )}
                  </div>
                </div>
              </>
            ) : null}
          </section>
        </div>
      )}

      <Modal open={openCreate} title="触发构建 Job" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">固定 Commit OID（40 位 SHA-1）</label>
            <input
              required
              value={commitOid}
              onChange={(e) => setCommitOid(e.target.value)}
              placeholder="40-char commit oid"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Pipeline 路径</label>
            <input
              value={pipelinePath}
              onChange={(e) => setPipelinePath(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              {createMutation.isPending ? '提交中...' : '触发构建'}
            </Button>
          </div>
        </form>
      </Modal>
    </div>
  );
}
