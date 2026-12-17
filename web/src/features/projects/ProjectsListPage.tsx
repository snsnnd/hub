import React, { useMemo, useState } from 'react';
import { Link, useNavigate } from 'react-router-dom';
import { useInfiniteQuery, useMutation, useQueryClient } from '@tanstack/react-query';
import { ArrowUpRight, FolderGit2, Plus, RotateCcw, Server, Settings, Trash2, Users } from 'lucide-react';
import { projectsApi } from '../../api/endpoints';
import type { Project } from '../../api/types';
import {
  Button,
  ConfirmDialog,
  ContextMenu,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  SearchInput,
  StatusBadge,
  copyText,
  formatTime,
  useDebouncedValue,
} from '../../components/ui';

export function ProjectsListPage() {
  const qc = useQueryClient();
  const navigate = useNavigate();
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [searchText, setSearchText] = useState('');
  const [showTrash, setShowTrash] = useState(false);
  const [purgeTarget, setPurgeTarget] = useState<Project | null>(null);
  const debouncedQ = useDebouncedValue(searchText, 220);
  const [ctxMenu, setCtxMenu] = useState<{ x: number; y: number; project: Project } | null>(null);

  const [openCreate, setOpenCreate] = useState(false);
  const [slug, setSlug] = useState('');
  const [name, setName] = useState('');
  const [description, setDescription] = useState('');

  const {
    data,
    isLoading,
    error,
    fetchNextPage,
    hasNextPage,
    isFetchingNextPage,
  } = useInfiniteQuery({
    queryKey: ['projects', debouncedQ, showTrash],
    initialPageParam: undefined as string | undefined,
    queryFn: ({ pageParam }) => projectsApi.list(pageParam, 50, debouncedQ, showTrash),
    getNextPageParam: (lastPage) => lastPage.next_cursor ?? undefined,
  });

  const createMutation = useMutation({
    mutationFn: () => projectsApi.create({ slug: slug.trim(), name: name.trim(), description: description.trim() }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['projects'] });
      setOpenCreate(false);
      setSelectedId(created.id);
      setSlug('');
      setName('');
      setDescription('');
    },
  });

  const restoreMutation = useMutation({
    mutationFn: (project: Project) => projectsApi.restore(project.id, project.version),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['projects'] }),
  });

  const purgeMutation = useMutation({
    mutationFn: (project: Project) => projectsApi.permanentDelete(project.id),
    onSuccess: () => {
      setPurgeTarget(null);
      setSelectedId(null);
      void qc.invalidateQueries({ queryKey: ['projects'] });
    },
  });

  const items = useMemo(() => {
    const raw = data?.pages.flatMap((page) => page.items) ?? [];
    const q = debouncedQ.trim().toLowerCase();
    if (!q) return raw;
    return raw.filter(
      (p) =>
        p.name.toLowerCase().includes(q) ||
        p.slug.toLowerCase().includes(q) ||
        (p.description || '').toLowerCase().includes(q)
    );
  }, [data?.pages, debouncedQ]);

  const activeProject = items.find((p) => p.id === selectedId) || items[0] || null;

  return (
    <div className="flex-1 flex flex-col min-h-0">
      {/* Compact Page Toolbar */}
      <div className="px-6 py-4 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-3">
        <div className="flex items-baseline gap-3">
          <h1 className="text-lg font-semibold text-[#161615]">工程</h1>
          <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{items.length} 个活跃工程</span>
        </div>
        <div className="flex items-center gap-2.5">
          <SearchInput
            value={searchText}
            onChange={setSearchText}
            placeholder="搜索工程名称、Slug 或描述..."
            className="w-60"
          />
          <label className="inline-flex items-center gap-1.5 text-xs text-[#52524E]">
            <input type="checkbox" checked={showTrash} onChange={(e) => setShowTrash(e.target.checked)} />
            工程回收站
          </label>
          <Button size="sm" onClick={() => setOpenCreate(true)} disabled={showTrash}>
            <Plus className="w-3.5 h-3.5" />
            新建工程
          </Button>
        </div>
      </div>

      <ErrorAlert error={error} />
      {isLoading && <LoadingBlock />}

      {!isLoading && items.length === 0 && (
        <div className="p-6">
          <EmptyState
            title={debouncedQ.trim() ? '未找到匹配的工程' : '当前没有工程'}
            description={
              debouncedQ.trim()
                ? '请尝试更换名称、Slug 或描述关键字。'
                : '创建一个工程容器，用于承载 Git 仓库、知识库、构建流水线与部署环境。'
            }
            action={
              debouncedQ.trim() ? (
                <Button size="sm" variant="secondary" onClick={() => setSearchText('')}>
                  清空搜索
                </Button>
              ) : (
                <Button onClick={() => setOpenCreate(true)}>新建工程</Button>
              )
            }
          />
        </div>
      )}

      {/* Master-Detail Split Pane */}
      {items.length > 0 && (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          {/* Left: High-density Project Table */}
          <div className="lg:col-span-8 border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-left border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84]">
                  <th className="py-2.5 pl-6 pr-3">名称 / Slug</th>
                  <th className="py-2.5 px-3">状态</th>
                  <th className="py-2.5 px-3 text-right">版本</th>
                  <th className="py-2.5 px-3 text-right">创建时间</th>
                  <th className="py-2.5 pl-3 pr-6 text-right">入口</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5] text-[13px]">
                {items.map((proj) => {
                  const isSelected = activeProject?.id === proj.id;
                  return (
                    <tr
                      key={proj.id}
                      onClick={() => setSelectedId(proj.id)}
                      onDoubleClick={() => navigate(`/projects/${proj.id}/repositories`)}
                      onContextMenu={(e) => {
                        e.preventDefault();
                        setSelectedId(proj.id);
                        setCtxMenu({ x: e.clientX, y: e.clientY, project: proj });
                      }}
                      title="双击直接进入工程，右键打开快捷菜单"
                      className={`cursor-pointer transition-colors ${
                        isSelected ? 'bg-[#F3F6FB]' : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-3 pl-6 pr-3">
                        <div className="flex items-center gap-2">
                          <span
                            className={`w-1 h-4 rounded-full ${
                              isSelected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          <div>
                            <div className="font-medium text-[#161615]">{proj.name}</div>
                            <div className="text-xs font-mono text-[#8A8A84]">{proj.slug}</div>
                          </div>
                        </div>
                      </td>
                      <td className="py-3 px-3 whitespace-nowrap">
                        <StatusBadge state={proj.state} />
                      </td>
                      <td className="py-3 px-3 text-right font-mono text-xs text-[#52524E] tabular-nums">
                        v{proj.version}
                      </td>
                      <td className="py-3 px-3 text-right font-mono text-xs text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(proj.created_at)}
                      </td>
                      <td className="py-3 pl-3 pr-6 text-right" onClick={(e) => e.stopPropagation()}>
                        <Link
                          to={`/projects/${proj.id}/repositories`}
                          className="inline-flex items-center gap-1 text-xs font-medium text-[#0B63CE] hover:underline"
                        >
                          打开
                          <ArrowUpRight className="w-3.5 h-3.5" />
                        </Link>
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
            {hasNextPage && (
              <div className="p-4 flex justify-center border-t border-[#E8E8E5]">
                <Button
                  size="sm"
                  variant="secondary"
                  disabled={isFetchingNextPage}
                  onClick={() => void fetchNextPage()}
                >
                  {isFetchingNextPage ? '加载中...' : '加载更多工程'}
                </Button>
              </div>
            )}
          </div>

          {/* Right: Contextual Inspector Pane */}
          {activeProject && (
            <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between">
              <div className="space-y-5">
                <div className="space-y-1.5">
                  <div className="flex items-center justify-between gap-2">
                    <span className="text-xs font-mono text-[#8A8A84]">{activeProject.slug}</span>
                    <StatusBadge state={activeProject.state} />
                  </div>
                  <h2 className="text-base font-semibold text-[#161615]">{activeProject.name}</h2>
                  <p className="text-[13px] text-[#52524E] leading-relaxed">
                    {activeProject.description || '无描述。'}
                  </p>
                </div>

                <div className="border-t border-[#E8E8E5] pt-4 space-y-1.5">
                  <div className="text-[11px] font-medium text-[#8A8A84] mb-2">工作区直达</div>
                  {showTrash ? (
                    <div className="flex gap-2">
                      <Button size="sm" variant="secondary" onClick={() => restoreMutation.mutate(activeProject)}>
                        <RotateCcw className="w-3.5 h-3.5" />恢复工程
                      </Button>
                      <Button size="sm" variant="danger" onClick={() => setPurgeTarget(activeProject)}>
                        <Trash2 className="w-3.5 h-3.5" />永久删除
                      </Button>
                    </div>
                  ) : [
                    { to: `/projects/${activeProject.id}/repositories`, label: 'Git 仓库与代码', icon: FolderGit2 },
                    { to: `/projects/${activeProject.id}/environments`, label: '部署环境与 SSH 证书', icon: Server },
                    { to: `/projects/${activeProject.id}/members`, label: '成员与角色授权', icon: Users },
                    { to: `/projects/${activeProject.id}/settings`, label: '工程元数据设置', icon: Settings },
                  ].map(({ to, label, icon: Icon }) => (
                    <Link key={to} to={to} className="flex items-center justify-between px-3 py-2 rounded-xl bg-white border border-[#E8E8E5] hover:border-[#0B63CE] text-[13px] text-[#161615] transition-colors">
                      <span className="flex items-center gap-2"><Icon className="w-4 h-4 text-[#52524E]" />{label}</span>
                      <ArrowUpRight className="w-3.5 h-3.5 text-[#8A8A84]" />
                    </Link>
                  ))}
                </div>

                <dl className="border-t border-[#E8E8E5] pt-4 grid grid-cols-2 gap-y-2.5 text-xs">
                  <dt className="text-[#8A8A84]">工程 ID</dt>
                  <dd className="font-mono text-right text-[#52524E] truncate">{activeProject.id}</dd>
                  <dt className="text-[#8A8A84]">乐观锁版本</dt>
                  <dd className="font-mono text-right text-[#52524E] tabular-nums">v{activeProject.version}</dd>
                  <dt className="text-[#8A8A84]">创建时间</dt>
                  <dd className="font-mono text-right text-[#52524E] tabular-nums">
                    {formatTime(activeProject.created_at)}
                  </dd>
                </dl>
              </div>
            </aside>
          )}
        </div>
      )}

      {ctxMenu && (
        <ContextMenu
          x={ctxMenu.x}
          y={ctxMenu.y}
          onClose={() => setCtxMenu(null)}
          items={[
            {
              label: '打开工程',
              onClick: () => navigate(`/projects/${ctxMenu.project.id}/repositories`),
            },
            {
              label: '部署环境与 SSH',
              onClick: () => navigate(`/projects/${ctxMenu.project.id}/environments`),
            },
            {
              label: '成员与角色授权',
              onClick: () => navigate(`/projects/${ctxMenu.project.id}/members`),
            },
            {
              label: '工程设置',
              onClick: () => navigate(`/projects/${ctxMenu.project.id}/settings`),
            },
            {
              label: '复制工程 ID',
              dividerBefore: true,
              onClick: () => void copyText(ctxMenu.project.id),
            },
          ]}
        />
      )}

      <Modal open={openCreate} title="新建工程" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Slug（小写字母、数字、连字符）</label>
            <input
              required
              pattern="^[a-z0-9](?:[a-z0-9-]*[a-z0-9])?$"
              value={slug}
              onChange={(e) => setSlug(e.target.value)}
              placeholder="my-platform"
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">工程名称</label>
            <input
              required
              value={name}
              onChange={(e) => setName(e.target.value)}
              placeholder="核心研发平台"
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">描述</label>
            <textarea
              rows={3}
              value={description}
              onChange={(e) => setDescription(e.target.value)}
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              {createMutation.isPending ? '创建中...' : '创建工程'}
            </Button>
          </div>
        </form>
      </Modal>
      <ConfirmDialog
        open={Boolean(purgeTarget)}
        title={`永久删除工程：${purgeTarget?.name || ''}`}
        description="永久删除后无法恢复，工程 Slug 将可重新使用。"
        confirmText={purgeTarget?.slug}
        confirmLabel="确认永久删除"
        isPending={purgeMutation.isPending}
        error={purgeMutation.error}
        onConfirm={() => purgeTarget && purgeMutation.mutate(purgeTarget)}
        onClose={() => setPurgeTarget(null)}
      />
    </div>
  );
}
