import React, { useMemo, useState } from 'react';
import { Link, useParams } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { ArrowRight, GitBranch, Plus } from 'lucide-react';
import { reposApi } from '../../api/endpoints';
import { useProjectContext } from './ProjectLayout';
import {
  Button,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  StatusBadge,
  formatTime,
} from '../../components/ui';

export function ProjectReposPage() {
  const { projectId = '' } = useParams();
  const { can } = useProjectContext();
  const qc = useQueryClient();

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [openCreate, setOpenCreate] = useState(false);
  const [slug, setSlug] = useState('');
  const [name, setName] = useState('');
  const [description, setDescription] = useState('');
  const [defaultBranch, setDefaultBranch] = useState('main');

  const { data, isLoading, error } = useQuery({
    queryKey: ['project-repos', projectId],
    queryFn: () => reposApi.list(projectId),
  });

  const repos = data?.items ?? [];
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
      setSelectedId(created.id);
      setSlug('');
      setName('');
      setDescription('');
      setDefaultBranch('main');
    },
  });

  const originPrefix =
    typeof window !== 'undefined' && window.location.origin.startsWith('http')
      ? window.location.origin
      : 'http://hub.internal';

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">Git 仓库</h2>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{repos.length}</span>}
        </div>
        {can('repository.create') && (
          <Button size="sm" onClick={() => setOpenCreate(true)}>
            <Plus className="w-3.5 h-3.5" />
            新建仓库
          </Button>
        )}
      </div>

      {error && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : repos.length === 0 ? (
        <EmptyState title="暂无仓库" description="新建一个 Git bare 仓库以开始版本托管与知识库管理。" />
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
                            <div className="font-medium text-[#161615] truncate">{r.name}</div>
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
                        <StatusBadge state={r.state} />
                      </td>
                      <td className="py-3 pl-3 pr-6 text-right text-xs font-mono text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(r.created_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          {/* Right Inspector Pane (4 cols) */}
          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeRepo && (
              <>
                <div className="space-y-5">
                  <div>
                    <div className="flex items-center justify-between gap-2">
                      <span className="text-[11px] font-mono text-[#8A8A84]">{activeRepo.slug}</span>
                      <StatusBadge state={activeRepo.state} />
                    </div>
                    <h3 className="text-base font-semibold text-[#161615] mt-1">{activeRepo.name}</h3>
                    <p className="text-xs text-[#52524E] mt-2 leading-relaxed">
                      {activeRepo.description || '未填写仓库描述。'}
                    </p>
                  </div>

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
