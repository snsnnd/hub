import React, { useEffect, useMemo, useState } from 'react';
import { Link, useNavigate, useParams } from 'react-router-dom';
import { useInfiniteQuery, useMutation, useQueryClient } from '@tanstack/react-query';
import { ArrowRight, GitBranch, Plus, RotateCcw, Trash2 } from 'lucide-react';
import { reposApi } from '../../api/endpoints';
import type { Repository } from '../../api/types';
import { useProjectContext } from './ProjectLayout';
import {
  Button,
  ContextMenu,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  SearchInput,
  StatusBadge,
  copyText,
  formatTime,
} from '../../components/ui';

export function ProjectReposPage() {
  const { projectId = '' } = useParams();
  const { can } = useProjectContext();
  const qc = useQueryClient();
  const navigate = useNavigate();

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [searchText, setSearchText] = useState('');
  const [showTrash, setShowTrash] = useState(false);
  const [ctxMenu, setCtxMenu] = useState<{ x: number; y: number; repo: Repository } | null>(null);

  const [openCreate, setOpenCreate] = useState(false);
  const [slug, setSlug] = useState('');
  const [name, setName] = useState('');
  const [description, setDescription] = useState('');
  const [defaultBranch, setDefaultBranch] = useState('main');

  const canManage = can('project.manage');

  const {
    data,
    isLoading,
    error,
    fetchNextPage,
    hasNextPage,
    isFetchingNextPage,
  } = useInfiniteQuery({
    queryKey: ['project-repos', projectId, showTrash],
    initialPageParam: undefined as string | undefined,
    queryFn: ({ pageParam }) => reposApi.list(projectId, pageParam, showTrash),
    getNextPageParam: (lastPage) => lastPage.next_cursor ?? undefined,
  });

  useEffect(() => {
    if (searchText.trim() && hasNextPage && !isFetchingNextPage) {
      void fetchNextPage();
    }
  }, [searchText, hasNextPage, isFetchingNextPage, fetchNextPage, data?.pages.length]);

  const repos = useMemo(() => {
    const raw = data?.pages.flatMap((page) => page.items) ?? [];
    const q = searchText.trim().toLowerCase();
    if (!q) return raw;
    return raw.filter(
      (r) =>
        r.name.toLowerCase().includes(q) ||
        r.slug.toLowerCase().includes(q) ||
        (r.description || '').toLowerCase().includes(q)
    );
  }, [data?.pages, searchText]);

  const activeRepo = useMemo(
    () => repos.find((r) => r.id === selectedId) ?? repos[0] ?? null,
    [repos, selectedId]
  );

  const createMutation = useMutation({
    mutationFn: () =>
      reposApi.create(projectId, {
        slug: slug.trim(),
        name: name.trim(),
        description: description.trim(),
        default_branch: defaultBranch.trim() || 'main',
      }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['project-repos', projectId] });
      setOpenCreate(false);
      setShowTrash(false);
      setSelectedId(created.id);
      setSlug('');
      setName('');
      setDescription('');
      setDefaultBranch('main');
    },
  });

  const recoverMutation = useMutation({
    mutationFn: (r: Repository) => reposApi.recover(r.id, r.version),
    onSuccess: () => {
      void qc.invalidateQueries({ queryKey: ['project-repos', projectId] });
    },
  });

  const originPrefix =
    typeof window !== 'undefined' && window.location.origin.startsWith('http')
      ? window.location.origin
      : 'http://hub.internal';

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-3 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">
            {showTrash ? '仓库回收站' : 'Git 仓库'}
          </h2>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{repos.length}</span>}
        </div>
        <div className="flex flex-wrap items-center gap-2.5">
          <SearchInput
            value={searchText}
            onChange={setSearchText}
            placeholder="搜索仓库名称或 Slug..."
            className="w-52"
          />
          {canManage && (
            <Button
              size="sm"
              variant={showTrash ? 'primary' : 'secondary'}
              onClick={() => {
                setShowTrash((prev) => !prev);
                setSelectedId(null);
              }}
            >
              <Trash2 className="w-3.5 h-3.5" />
              {showTrash ? '返回活跃仓库' : '回收站'}
            </Button>
          )}
          {!showTrash && can('repository.create') && (
            <Button size="sm" onClick={() => setOpenCreate(true)}>
              <Plus className="w-3.5 h-3.5" />
              新建仓库
            </Button>
          )}
        </div>
      </div>

      {(error || recoverMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error || recoverMutation.error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : repos.length === 0 ? (
        <div className="p-6">
          <EmptyState
            title={
              searchText.trim()
                ? '未找到匹配的仓库'
                : showTrash
                  ? '回收站为空'
                  : '暂无仓库'
            }
            description={
              searchText.trim()
                ? '请尝试调整搜索关键词。'
                : showTrash
                  ? '软删除的仓库会暂存在此，管理员可在离线清理前一键恢复。'
                  : '新建一个 Git bare 仓库以开始版本托管与知识库管理。'
            }
            action={
              searchText.trim() ? (
                <Button size="sm" variant="secondary" onClick={() => setSearchText('')}>
                  清空搜索
                </Button>
              ) : undefined
            }
          />
        </div>
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          {/* Left Master Table (8 cols) */}
          <div className="lg:col-span-8 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">仓库名称</th>
                  <th className="py-2 px-3 font-medium">默认分支</th>
                  <th className="py-2 px-3 font-medium">状态</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">创建时间</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {repos.map((r) => {
                  const selected = activeRepo?.id === r.id;
                  return (
                    <tr
                      key={r.id}
                      onClick={() => setSelectedId(r.id)}
                      onDoubleClick={() => {
                        if (!showTrash) {
                          navigate(`/projects/${projectId}/repos/${r.id}/code`);
                        }
                      }}
                      onContextMenu={(e) => {
                        e.preventDefault();
                        setSelectedId(r.id);
                        setCtxMenu({ x: e.clientX, y: e.clientY, repo: r });
                      }}
                      title={showTrash ? undefined : '双击直接进入仓库，右键打开快捷菜单'}
                      className={`cursor-pointer transition-colors ${
                        selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-3 pl-6 pr-3">
                        <div className="flex items-center gap-2">
                          <span
                            className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                              selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          <div className="min-w-0">
                            <div
                              className={`font-medium truncate ${
                                showTrash ? 'text-[#8A8A84] line-through' : 'text-[#161615]'
                              }`}
                            >
                              {r.name}
                            </div>
                            <div className="text-[11px] font-mono text-[#8A8A84] truncate">{r.slug}</div>
                          </div>
                        </div>
                      </td>
                      <td className="py-3 px-3 font-mono text-xs text-[#52524E]">
                        <span className="inline-flex items-center gap-1">
                          <GitBranch className="w-3 h-3 text-[#8A8A84]" />
                          {r.default_branch}
                        </span>
                      </td>
                      <td className="py-3 px-3">
                        <StatusBadge state={showTrash ? 'deleted' : r.state} />
                      </td>
                      <td className="py-3 pl-3 pr-6 text-right text-xs font-mono text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(r.created_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
            {hasNextPage && !searchText.trim() && (
              <div className="p-4 flex justify-center border-t border-[#E8E8E5]">
                <Button
                  size="sm"
                  variant="secondary"
                  disabled={isFetchingNextPage}
                  onClick={() => void fetchNextPage()}
                >
                  {isFetchingNextPage ? '加载中...' : '加载更多仓库'}
                </Button>
              </div>
            )}
            {searchText.trim() && isFetchingNextPage && (
              <div className="p-3 text-center text-xs text-[#8A8A84] border-t border-[#E8E8E5]">
                正在搜索后续页面...
              </div>
            )}
          </div>

          {/* Right Inspector Pane (4 cols) */}
          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeRepo && (
              <>
                <div className="space-y-5">
                  <div>
                    <div className="flex items-center justify-between gap-2">
                      <span className="text-[11px] font-mono text-[#8A8A84]">{activeRepo.slug}</span>
                      <StatusBadge state={showTrash ? 'deleted' : activeRepo.state} />
                    </div>
                    <h3
                      className={`text-base font-semibold mt-1 ${
                        showTrash ? 'text-[#8A8A84] line-through' : 'text-[#161615]'
                      }`}
                    >
                      {activeRepo.name}
                    </h3>
                    <p className="text-xs text-[#52524E] mt-2 leading-relaxed">
                      {activeRepo.description || '未填写仓库描述。'}
                    </p>
                  </div>

                  {showTrash ? (
                    <div className="border-t border-[#E8E8E5] pt-4 space-y-3">
                      <p className="text-xs text-[#52524E] leading-relaxed">
                        该仓库目前位于回收站（data/trash/），恢复后将重新开放 API、Web 浏览与 Git 访问。
                      </p>
                      <Button
                        size="sm"
                        disabled={recoverMutation.isPending}
                        onClick={() => recoverMutation.mutate(activeRepo)}
                      >
                        <RotateCcw className="w-3.5 h-3.5" />
                        {recoverMutation.isPending ? '恢复中...' : '从回收站恢复仓库'}
                      </Button>
                    </div>
                  ) : (
                    <>
                      <div className="border-t border-[#E8E8E5] pt-4 space-y-2">
                        <div className="text-[11px] font-medium text-[#8A8A84]">Clone URL</div>
                        <div className="flex items-center justify-between gap-2 px-2.5 py-2 bg-white border border-[#E8E8E5] rounded-xl">
                          <code className="text-[11px] font-mono text-[#161615] truncate">
                            {`${originPrefix}${activeRepo.clone_url}`}
                          </code>
                          <CopyButton text={`${originPrefix}${activeRepo.clone_url}`} label="复制" />
                        </div>
                      </div>

                      <div className="border-t border-[#E8E8E5] pt-4 space-y-1.5">
                        <div className="text-[11px] font-medium text-[#8A8A84] mb-2">工作区入口</div>
                        {[
                          { label: '代码浏览与在线提交', to: `/projects/${projectId}/repos/${activeRepo.id}/code` },
                          { label: 'Markdown 知识库', to: `/projects/${projectId}/repos/${activeRepo.id}/knowledge` },
                          { label: '构建任务 (Jobs)', to: `/projects/${projectId}/repos/${activeRepo.id}/jobs` },
                          { label: '发布版本 (Releases)', to: `/projects/${projectId}/repos/${activeRepo.id}/releases` },
                          { label: '仓库附件', to: `/projects/${projectId}/repos/${activeRepo.id}/attachments` },
                        ].map((item) => (
                          <Link
                            key={item.to}
                            to={item.to}
                            className="flex items-center justify-between px-3 py-2 rounded-xl bg-white border border-[#E8E8E5] hover:border-[#161615] text-xs font-medium text-[#161615] transition-colors"
                          >
                            <span>{item.label}</span>
                            <ArrowRight className="w-3.5 h-3.5 text-[#8A8A84]" />
                          </Link>
                        ))}
                      </div>
                    </>
                  )}
                </div>

                <div className="border-t border-[#E8E8E5] pt-3 space-y-1.5 text-[11px] font-mono text-[#8A8A84]">
                  <div className="flex justify-between gap-2">
                    <span>默认分支</span>
                    <span className="text-[#52524E]">{activeRepo.default_branch}</span>
                  </div>
                  <div className="flex justify-between gap-2">
                    <span>版本</span>
                    <span className="text-[#52524E] tabular-nums">v{activeRepo.version}</span>
                  </div>
                  <div className="flex justify-between gap-2">
                    <span>UUID</span>
                    <span className="text-[#52524E] truncate max-w-[180px]">{activeRepo.id}</span>
                  </div>
                </div>
              </>
            )}
          </aside>
        </div>
      )}

      {ctxMenu && (
        <ContextMenu
          x={ctxMenu.x}
          y={ctxMenu.y}
          onClose={() => setCtxMenu(null)}
          items={
            showTrash
              ? [
                  {
                    label: '从回收站恢复仓库',
                    onClick: () => recoverMutation.mutate(ctxMenu.repo),
                  },
                  {
                    label: '复制仓库 UUID',
                    dividerBefore: true,
                    onClick: () => void copyText(ctxMenu.repo.id),
                  },
                ]
              : [
                  {
                    label: '打开代码仓库',
                    onClick: () => navigate(`/projects/${projectId}/repos/${ctxMenu.repo.id}/code`),
                  },
                  {
                    label: '提交记录',
                    onClick: () => navigate(`/projects/${projectId}/repos/${ctxMenu.repo.id}/commits`),
                  },
                  {
                    label: '分支与标签',
                    onClick: () => navigate(`/projects/${projectId}/repos/${ctxMenu.repo.id}/refs`),
                  },
                  {
                    label: '仓库设置',
                    onClick: () => navigate(`/projects/${projectId}/repos/${ctxMenu.repo.id}/settings`),
                  },
                  {
                    label: '复制 Clone URL',
                    dividerBefore: true,
                    onClick: () => void copyText(`${originPrefix}${ctxMenu.repo.clone_url}`),
                  },
                  {
                    label: '复制仓库 UUID',
                    onClick: () => void copyText(ctxMenu.repo.id),
                  },
                ]
          }
        />
      )}

      <Modal open={openCreate} title="新建 Git 仓库" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Slug</label>
            <input
              required
              pattern="^[a-z0-9](?:[a-z0-9-]*[a-z0-9])?$"
              value={slug}
              onChange={(e) => setSlug(e.target.value)}
              placeholder="backend-api"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">仓库名称</label>
            <input
              required
              value={name}
              onChange={(e) => setName(e.target.value)}
              placeholder="后端服务仓库"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">默认分支</label>
            <input
              value={defaultBranch}
              onChange={(e) => setDefaultBranch(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">描述</label>
            <textarea
              rows={2}
              value={description}
              onChange={(e) => setDescription(e.target.value)}
              className="w-full p-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              {createMutation.isPending ? '创建中...' : '创建仓库'}
            </Button>
          </div>
        </form>
      </Modal>
    </div>
  );
}
