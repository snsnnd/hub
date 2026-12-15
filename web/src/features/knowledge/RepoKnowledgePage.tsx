import React, { useState } from 'react';
import { useSearchParams } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import ReactMarkdown from 'react-markdown';
import remarkGfm from 'remark-gfm';
import { BookOpen, Edit3, PanelLeftClose, PanelLeftOpen, RefreshCw, Save, Search } from 'lucide-react';
import { knowledgeApi, reposApi } from '../../api/endpoints';
import { useRepoContext } from '../repositories/RepoLayout';
import { Button, EmptyState, ErrorAlert, LoadingBlock, StatusBadge } from '../../components/ui';

export function RepoKnowledgePage() {
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();
  const [searchParams, setSearchParams] = useSearchParams();
  const selectedPath = searchParams.get('path') || '';

  const [searchInput, setSearchInput] = useState('');
  const [activeSearch, setActiveSearch] = useState('');
  const [editing, setEditing] = useState(false);
  const [draft, setDraft] = useState('');
  const [commitMsg, setCommitMsg] = useState('');
  const [treeCollapsed, setTreeCollapsed] = useState(false);

  const treeQuery = useQuery({
    queryKey: ['repo-knowledge-tree', repo.id],
    queryFn: () => knowledgeApi.tree(repo.id),
  });

  const statusQuery = useQuery({
    queryKey: ['repo-knowledge-status', repo.id],
    queryFn: () => knowledgeApi.indexStatus(repo.id),
  });

  const pageQuery = useQuery({
    queryKey: ['repo-knowledge-page', repo.id, selectedPath],
    queryFn: () => knowledgeApi.page(repo.id, selectedPath),
    enabled: Boolean(selectedPath),
  });

  const searchQuery = useQuery({
    queryKey: ['repo-knowledge-search', repo.id, activeSearch],
    queryFn: () => knowledgeApi.search(repo.id, activeSearch),
    enabled: activeSearch.length > 0,
  });

  const refsQuery = useQuery({
    queryKey: ['repo-refs', repo.id],
    queryFn: () => reposApi.listRefs(repo.id),
  });

  const reindexMutation = useMutation({
    mutationFn: () => knowledgeApi.reindex(repo.id),
    onSuccess: () => {
      void qc.invalidateQueries({ queryKey: ['repo-knowledge-status', repo.id] });
      void qc.invalidateQueries({ queryKey: ['repo-knowledge-tree', repo.id] });
    },
  });

  const saveMutation = useMutation({
    mutationFn: () => {
      const defaultRef = `refs/heads/${repo.default_branch}`;
      const head = refsQuery.data?.items.find((r) => r.name === defaultRef);
      return knowledgeApi.commit(repo.id, {
        branch: defaultRef,
        expected_head_oid: head?.oid ?? null,
        message: commitMsg.trim() || `docs: update ${selectedPath}`,
        changes: [{ op: 'upsert', path: selectedPath, text: draft }],
      });
    },
    onSuccess: () => {
      setEditing(false);
      setCommitMsg('');
      void qc.invalidateQueries({ queryKey: ['repo-knowledge-page', repo.id, selectedPath] });
      void qc.invalidateQueries({ queryKey: ['repo-knowledge-status', repo.id] });
      void qc.invalidateQueries({ queryKey: ['repo-refs', repo.id] });
    },
  });

  const canWrite = can('repository.write') && repo.state === 'ready';

  return (
    <div className="flex-1 flex flex-col min-h-0">
      {/* Compact Read-mode Toolbar */}
      <div className="px-4 h-11 border-b border-[#E8E8E5] bg-[#F7F7F6]/60 flex items-center justify-between gap-4">
        <div className="flex items-center gap-2.5 flex-1 max-w-md">
          <button
            type="button"
            onClick={() => setTreeCollapsed((v) => !v)}
            className="p-1 rounded text-[#52524E] hover:text-[#161615] hover:bg-[#EAEAE6] transition-colors shrink-0"
            title={treeCollapsed ? '展开文档目录' : '收起文档目录'}
          >
            {treeCollapsed ? <PanelLeftOpen className="w-3.5 h-3.5" /> : <PanelLeftClose className="w-3.5 h-3.5" />}
          </button>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            setActiveSearch(searchInput.trim());
          }}
          className="flex items-center gap-2 flex-1 max-w-sm"
        >
          <div className="relative flex-1">
            <Search className="w-3.5 h-3.5 text-[#8A8A84] absolute left-2.5 top-1/2 -translate-y-1/2" />
            <input
              value={searchInput}
              onChange={(e) => setSearchInput(e.target.value)}
              placeholder="检索本仓库文档..."
              className="w-full h-7 pl-8 pr-3 bg-white border border-[#D4D4CF] rounded-xl text-xs focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          {activeSearch && (
            <Button
              type="button"
              size="sm"
              variant="ghost"
              onClick={() => {
                setSearchInput('');
                setActiveSearch('');
              }}
            >
              清除
            </Button>
          )}
        </form>
        </div>

        <div className="flex items-center gap-3 text-xs">
          {statusQuery.data && (
            <div className="flex items-center gap-2.5">
              <StatusBadge state={statusQuery.data.status} />
              <span className="font-mono text-[#8A8A84] tabular-nums">
                {statusQuery.data.page_count} 页 · {statusQuery.data.root}
              </span>
            </div>
          )}
          {canWrite && (
            <Button
              size="sm"
              variant="secondary"
              disabled={reindexMutation.isPending}
              onClick={() => reindexMutation.mutate()}
            >
              <RefreshCw className={`w-3 h-3 ${reindexMutation.isPending ? 'animate-spin' : ''}`} />
              重建索引
            </Button>
          )}
        </div>
      </div>

      {/* Split Pane: Left Doc Tree (250px) + Right 68ch Reading Canvas */}
      <div className="flex-1 flex min-h-0">
        {!treeCollapsed && (
        <aside className="w-[250px] shrink-0 border-r border-[#E8E8E5] bg-[#F7F7F6]/40 overflow-y-auto py-2">
          {activeSearch && searchQuery.data && (
            <div className="px-3 pb-3 mb-2 border-b border-[#E8E8E5] space-y-1">
              <div className="text-[11px] font-medium text-[#8A8A84]">
                检索命中 ({searchQuery.data.hits.length})
              </div>
              {searchQuery.data.hits.map((h) => (
                <button
                  key={h.path}
                  onClick={() => {
                    setSearchParams({ path: h.path });
                    setEditing(false);
                  }}
                  className="w-full text-left px-2 py-1.5 rounded hover:bg-[#EFEFEC]"
                >
                  <div className="text-xs font-medium text-[#0B63CE] truncate">{h.title || h.path}</div>
                  <div className="text-[11px] text-[#52524E] line-clamp-2">{h.snippet}</div>
                </button>
              ))}
            </div>
          )}

          <div className="px-4 py-1 text-[11px] font-medium text-[#8A8A84]">文档目录</div>
          {treeQuery.isLoading ? (
            <LoadingBlock />
          ) : treeQuery.error ? (
            <div className="p-3">
              <ErrorAlert error={treeQuery.error} />
            </div>
          ) : !treeQuery.data || treeQuery.data.items.length === 0 ? (
            <div className="px-4 py-3 text-xs text-[#8A8A84]">知识库目录暂无 Markdown 文档。</div>
          ) : (
            <div className="space-y-0.5 mt-1">
              {treeQuery.data.items
                .filter((i) => i.type === 'file' || i.type === 'blob')
                .map((item) => {
                  const active = selectedPath === item.path;
                  return (
                    <button
                      key={item.path}
                      onClick={() => {
                        setSearchParams({ path: item.path });
                        setEditing(false);
                      }}
                      className={`w-full h-8 px-4 text-left text-xs font-mono flex items-center gap-2 transition-colors ${
                        active
                          ? 'bg-[#EAEAE6] text-[#161615] font-medium'
                          : 'text-[#52524E] hover:bg-[#EFEFEC] hover:text-[#161615]'
                      }`}
                    >
                      <BookOpen className="w-3.5 h-3.5 text-[#8A8A84] shrink-0" />
                      <span className="truncate">{item.name}</span>
                    </button>
                  );
                })}
            </div>
          )}
        </aside>
        )}

        <section className="flex-1 min-w-0 overflow-y-auto px-10 py-8 bg-white">
          {!selectedPath ? (
            <EmptyState title="选择左侧文档开始阅读" description="推送或在线保存 Markdown 后将自动更新 FTS5 全文索引。" />
          ) : pageQuery.isLoading ? (
            <LoadingBlock />
          ) : pageQuery.error ? (
            <ErrorAlert error={pageQuery.error} />
          ) : pageQuery.data ? (
            <div className="max-w-[68ch] space-y-5">
              <div className="flex items-center justify-between gap-4 pb-3 border-b border-[#E8E8E5]">
                <span className="text-xs font-mono text-[#8A8A84]">{pageQuery.data.path}</span>
                {canWrite && !editing && (
                  <Button
                    size="sm"
                    variant="secondary"
                    onClick={() => {
                      setDraft(pageQuery.data.content);
                      setEditing(true);
                    }}
                  >
                    <Edit3 className="w-3 h-3" />
                    编辑
                  </Button>
                )}
              </div>

              {editing ? (
                <div className="space-y-3">
                  <ErrorAlert error={saveMutation.error} />
                  <textarea
                    rows={18}
                    value={draft}
                    onChange={(e) => setDraft(e.target.value)}
                    className="w-full p-4 border border-[#D4D4CF] rounded-xl font-mono text-xs leading-6"
                  />
                  <div className="flex items-center gap-2">
                    <input
                      value={commitMsg}
                      onChange={(e) => setCommitMsg(e.target.value)}
                      placeholder={`docs: update ${selectedPath}`}
                      className="flex-1 h-8 px-3 border border-[#D4D4CF] rounded-xl text-xs"
                    />
                    <Button size="sm" variant="secondary" onClick={() => setEditing(false)}>
                      取消
                    </Button>
                    <Button size="sm" disabled={saveMutation.isPending} onClick={() => saveMutation.mutate()}>
                      <Save className="w-3 h-3" />
                      保存提交
                    </Button>
                  </div>
                </div>
              ) : (
                <article className="markdown-body">
                  <ReactMarkdown remarkPlugins={[remarkGfm]}>{pageQuery.data.content}</ReactMarkdown>
                </article>
              )}
            </div>
          ) : null}
        </section>
      </div>
    </div>
  );
}
