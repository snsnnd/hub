import React, { useState } from 'react';
import { useQuery } from '@tanstack/react-query';
import { GitCommitHorizontal, GitCompare, X } from 'lucide-react';
import { reposApi } from '../../api/endpoints';
import { useRepoContext } from './RepoLayout';
import { Badge, Button, EmptyState, ErrorAlert, LoadingBlock, formatTime } from '../../components/ui';

export function RepoCommitsPage() {
  const { repo } = useRepoContext();
  const [selectedRef, setSelectedRef] = useState(`refs/heads/${repo.default_branch}`);
  const [selectedOid, setSelectedOid] = useState<string | null>(null);
  const [diffBase, setDiffBase] = useState('');
  const [diffHead, setDiffHead] = useState('');
  const [runDiff, setRunDiff] = useState<{ base: string; head: string } | null>(null);

  const refsQuery = useQuery({
    queryKey: ['repo-refs', repo.id],
    queryFn: () => reposApi.listRefs(repo.id),
  });

  const commitsQuery = useQuery({
    queryKey: ['repo-commits', repo.id, selectedRef],
    queryFn: () => reposApi.commits(repo.id, selectedRef),
  });

  const detailQuery = useQuery({
    queryKey: ['repo-commit-detail', repo.id, selectedOid],
    queryFn: () => reposApi.commitDetail(repo.id, selectedOid!),
    enabled: Boolean(selectedOid),
  });

  const diffQuery = useQuery({
    queryKey: ['repo-diff', repo.id, runDiff?.base, runDiff?.head],
    queryFn: () => reposApi.diff(repo.id, runDiff!.base, runDiff!.head),
    enabled: Boolean(runDiff),
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      {/* Compact Toolbar: Ref Selector + Two-Point Diff */}
      <div className="px-6 py-2.5 border-b border-[#E8E8E5] bg-[#F7F7F6]/60 flex flex-wrap items-center justify-between gap-3">
        <div className="flex items-center gap-2">
          <span className="text-[11px] font-medium text-[#8A8A84]">分支/标签</span>
          <select
            value={selectedRef}
            onChange={(e) => {
              setSelectedRef(e.target.value);
              setSelectedOid(null);
            }}
            className="h-7 px-2.5 bg-white border border-[#D4D4CF] rounded-xl text-xs font-mono text-[#161615] focus:outline-none focus:border-[#0B63CE]"
          >
            {(refsQuery.data?.items || []).map((r) => (
              <option key={r.name} value={r.name}>
                {r.name}
              </option>
            ))}
          </select>
        </div>

        <form
          onSubmit={(e) => {
            e.preventDefault();
            if (diffBase.trim() && diffHead.trim()) {
              setRunDiff({ base: diffBase.trim(), head: diffHead.trim() });
            }
          }}
          className="flex items-center gap-2 flex-wrap"
        >
          <input
            value={diffBase}
            onChange={(e) => setDiffBase(e.target.value)}
            placeholder="Base ref / OID"
            className="w-40 h-7 px-2.5 bg-white border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
          />
          <span className="text-xs text-[#8A8A84]">..</span>
          <input
            value={diffHead}
            onChange={(e) => setDiffHead(e.target.value)}
            placeholder="Head ref / OID"
            className="w-40 h-7 px-2.5 bg-white border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
          />
          <Button type="submit" size="sm" variant="secondary">
            <GitCompare className="w-3.5 h-3.5" />
            两点 Diff
          </Button>
        </form>
      </div>

      {/* Inline Diff Drawer when active */}
      {runDiff && (
        <div className="border-b border-[#E8E8E5] bg-white px-6 py-4 space-y-2.5">
          <div className="flex items-center justify-between text-xs">
            <div className="flex items-center gap-3 font-mono text-[#52524E]">
              <span>
                {runDiff.base} .. {runDiff.head}
              </span>
              {diffQuery.data && (
                <>
                  <span className="tabular-nums">{diffQuery.data.stats.files_changed} 文件</span>
                  <span className="text-[#15803D] tabular-nums">+{diffQuery.data.stats.insertions}</span>
                  <span className="text-[#C81E1E] tabular-nums">-{diffQuery.data.stats.deletions}</span>
                </>
              )}
            </div>
            <button
              onClick={() => setRunDiff(null)}
              className="p-1 rounded text-[#8A8A84] hover:text-[#161615] hover:bg-[#F7F7F6]"
              title="关闭 Diff"
            >
              <X className="w-3.5 h-3.5" />
            </button>
          </div>
          {diffQuery.isLoading && <LoadingBlock text="计算 Diff..." />}
          {diffQuery.error && <ErrorAlert error={diffQuery.error} />}
          {diffQuery.data && (
            <pre className="p-3.5 rounded-xl bg-[#161615] text-[#F7F7F6] font-mono text-xs overflow-x-auto max-h-80 leading-5">
              {diffQuery.data.patch || '(无文本差异)'}
            </pre>
          )}
        </div>
      )}

      {commitsQuery.error && (
        <div className="px-6 pt-4">
          <ErrorAlert error={commitsQuery.error} />
        </div>
      )}

      {commitsQuery.isLoading ? (
        <LoadingBlock />
      ) : !commitsQuery.data || commitsQuery.data.items.length === 0 ? (
        <EmptyState title="暂无提交记录" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          {/* Left Commit List (5 cols) */}
          <div className="lg:col-span-5 lg:border-r border-[#E8E8E5] divide-y divide-[#E8E8E5] overflow-y-auto">
            {commitsQuery.data.items.map((c) => {
              const selected = selectedOid === c.oid;
              return (
                <button
                  key={c.oid}
                  onClick={() => setSelectedOid(c.oid)}
                  className={`w-full px-5 py-3 text-left transition-colors ${
                    selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                  }`}
                >
                  <div className="flex items-center justify-between gap-2">
                    <span className="font-medium text-[13px] text-[#161615] truncate">{c.subject}</span>
                    <code className="text-[11px] font-mono text-[#0B63CE] shrink-0">{c.oid.slice(0, 7)}</code>
                  </div>
                  <div className="text-[11px] text-[#8A8A84] mt-1 flex items-center justify-between">
                    <span className="truncate">{c.author_name}</span>
                    <span className="font-mono tabular-nums">{formatTime(c.authored_at)}</span>
                  </div>
                </button>
              );
            })}
          </div>

          {/* Right Commit Detail (7 cols) */}
          <section className="lg:col-span-7 p-6 bg-white overflow-y-auto">
            {!selectedOid ? (
              <div className="py-16 text-center text-xs text-[#8A8A84] flex flex-col items-center gap-2">
                <GitCommitHorizontal className="w-5 h-5 text-[#A1A19B]" />
                <span>选择左侧提交查看完整信息与文件变更</span>
              </div>
            ) : detailQuery.isLoading ? (
              <LoadingBlock />
            ) : detailQuery.error ? (
              <ErrorAlert error={detailQuery.error} />
            ) : detailQuery.data ? (
              <div className="space-y-5">
                <div className="border-b border-[#E8E8E5] pb-4">
                  <h3 className="text-base font-semibold text-[#161615]">{detailQuery.data.subject}</h3>
                  <div className="text-xs font-mono text-[#8A8A84] mt-1.5">{detailQuery.data.oid}</div>
                  <div className="text-xs text-[#52524E] mt-1">
                    {detailQuery.data.author_name} &lt;{detailQuery.data.author_email}&gt; ·{' '}
                    <span className="font-mono tabular-nums">{formatTime(detailQuery.data.authored_at)}</span>
                  </div>
                </div>

                {detailQuery.data.message && (
                  <pre className="p-3.5 bg-[#F7F7F6] rounded-xl text-xs text-[#161615] whitespace-pre-wrap border border-[#E8E8E5] font-mono">
                    {detailQuery.data.message}
                  </pre>
                )}

                {detailQuery.data.files && detailQuery.data.files.length > 0 && (
                  <div className="space-y-2">
                    <div className="text-xs font-semibold text-[#161615]">
                      变更文件 ({detailQuery.data.files.length})
                    </div>
                    <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl">
                      {detailQuery.data.files.map((f) => (
                        <div key={f.path} className="px-3.5 py-2 flex items-center justify-between text-xs font-mono">
                          <span className="truncate text-[#161615]">{f.path}</span>
                          <span className="flex items-center gap-2.5 shrink-0 tabular-nums">
                            <Badge>{f.status}</Badge>
                            <span className="text-[#15803D]">+{f.insertions}</span>
                            <span className="text-[#C81E1E]">-{f.deletions}</span>
                          </span>
                        </div>
                      ))}
                    </div>
                  </div>
                )}
              </div>
            ) : null}
          </section>
        </div>
      )}
    </div>
  );
}
