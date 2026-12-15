import React, { useMemo, useState } from 'react';
import { Link, useSearchParams } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { ArrowRight, BookOpen, Search } from 'lucide-react';
import { knowledgeApi } from '../../api/endpoints';
import { Button, EmptyState, ErrorAlert, LoadingBlock } from '../../components/ui';

export function GlobalSearchPage() {
  const [searchParams, setSearchParams] = useSearchParams();
  const initialQ = searchParams.get('q') || '';
  const [input, setInput] = useState(initialQ);
  const [selectedKey, setSelectedKey] = useState<string | null>(null);

  const q = searchParams.get('q') || '';

  const { data, isLoading, error } = useQuery({
    queryKey: ['global-knowledge-search', q],
    queryFn: () => knowledgeApi.globalSearch(q, 50),
    enabled: q.trim().length > 0,
  });

  const hits = data?.hits ?? [];
  const activeHit = useMemo(
    () => hits.find((h) => `${h.repository_id}:${h.path}` === selectedKey) ?? hits[0] ?? null,
    [hits, selectedKey]
  );

  const onSubmit = (e: React.FormEvent) => {
    e.preventDefault();
    const trimmed = input.trim();
    if (trimmed) {
      setSelectedKey(null);
      setSearchParams({ q: trimmed });
    }
  };

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] bg-white flex flex-wrap items-center justify-between gap-4">
        <div className="flex items-center gap-2.5">
          <h1 className="text-[15px] font-semibold text-[#161615]">跨仓库知识库检索</h1>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{hits.length} 条命中</span>}
        </div>
        <form onSubmit={onSubmit} className="flex items-center gap-2 flex-1 max-w-md">
          <div className="relative flex-1">
            <Search className="w-3.5 h-3.5 text-[#8A8A84] absolute left-2.5 top-1/2 -translate-y-1/2" />
            <input
              value={input}
              onChange={(e) => setInput(e.target.value)}
              placeholder="输入关键词检索所有可读仓库的 Markdown..."
              className="w-full h-8 pl-8 pr-3 bg-[#F7F7F6] border border-[#E8E8E5] rounded-xl text-xs text-[#161615] placeholder-[#8A8A84] focus:bg-white focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <Button type="submit" size="sm">
            检索
          </Button>
        </form>
      </div>

      {error && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock text="检索中..." />
      ) : !q ? (
        <EmptyState title="输入关键词开始检索" description="按当前账号的仓库可读权限自动过滤，基于 SQLite FTS5 trigram 索引。" />
      ) : hits.length === 0 ? (
        <EmptyState title="未找到匹配文档" description={`关键词 “${data?.query || q}” 在可读仓库知识库中无结果。`} />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-7 lg:border-r border-[#E8E8E5] divide-y divide-[#E8E8E5] overflow-y-auto">
            {hits.map((hit) => {
              const key = `${hit.repository_id}:${hit.path}`;
              const selected = activeHit && `${activeHit.repository_id}:${activeHit.path}` === key;
              return (
                <button
                  key={key}
                  onClick={() => setSelectedKey(key)}
                  className={`w-full px-6 py-3.5 text-left transition-colors ${
                    selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                  }`}
                >
                  <div className="flex items-center justify-between gap-2">
                    <span className="font-medium text-sm text-[#161615] flex items-center gap-1.5 truncate">
                      <BookOpen className="w-3.5 h-3.5 text-[#8A8A84] shrink-0" />
                      {hit.title || hit.path}
                    </span>
                    <span className="text-[11px] font-mono text-[#8A8A84] shrink-0">{hit.repository_slug}</span>
                  </div>
                  <div className="text-[11px] font-mono text-[#8A8A84] mt-0.5 truncate">{hit.path}</div>
                  <p className="text-xs text-[#52524E] mt-1.5 line-clamp-2 leading-relaxed">{hit.snippet}</p>
                </button>
              );
            })}
          </div>

          <aside className="lg:col-span-5 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeHit && (
              <>
                <div className="space-y-4">
                  <div>
                    <div className="text-[11px] font-mono text-[#8A8A84]">
                      {activeHit.repository_name} ({activeHit.repository_slug})
                    </div>
                    <h3 className="text-base font-semibold text-[#161615] mt-1">
                      {activeHit.title || activeHit.path}
                    </h3>
                    <div className="text-xs font-mono text-[#52524E] mt-1">{activeHit.path}</div>
                  </div>
                  <div className="border-t border-[#E8E8E5] pt-4 text-sm text-[#161615] leading-relaxed">
                    {activeHit.snippet}
                  </div>
                </div>

                <Link
                  to={`/projects/${activeHit.project_id}/repos/${activeHit.repository_id}/knowledge?path=${encodeURIComponent(
                    activeHit.path
                  )}`}
                  className="flex items-center justify-between px-3 py-2.5 rounded-xl bg-[#18181B] hover:bg-[#27272A] text-white text-xs font-medium transition-colors"
                >
                  <span>在知识库中打开全文</span>
                  <ArrowRight className="w-3.5 h-3.5" />
                </Link>
              </>
            )}
          </aside>
        </div>
      )}
    </div>
  );
}
