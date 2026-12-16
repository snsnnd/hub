import React, { useState } from 'react';
import { useNavigate, useParams } from 'react-router-dom';
import { useMutation, useQueryClient } from '@tanstack/react-query';
import { reposApi } from '../../api/endpoints';
import { useRepoContext } from './RepoLayout';
import { Button, ConfirmDialog, ErrorAlert, StatusBadge } from '../../components/ui';

export function RepoSettingsPage() {
  const { projectId = '' } = useParams();
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();
  const navigate = useNavigate();

  const [name, setName] = useState(repo.name);
  const [slug, setSlug] = useState(repo.slug);
  const [description, setDescription] = useState(repo.description);
  const [defaultBranch, setDefaultBranch] = useState(repo.default_branch);
  const [saved, setSaved] = useState(false);
  const [confirmDelete, setConfirmDelete] = useState(false);

  const updateMutation = useMutation({
    mutationFn: () =>
      reposApi.update(repo.id, repo.version, {
        name: name.trim(),
        slug: slug.trim(),
        description: description.trim(),
        default_branch: defaultBranch.trim(),
      }),
    onSuccess: () => {
      setSaved(true);
      void qc.invalidateQueries({ queryKey: ['repo', repo.id] });
      setTimeout(() => setSaved(false), 2000);
    },
  });

  const archiveMutation = useMutation({
    mutationFn: () =>
      repo.state === 'archived'
        ? reposApi.restore(repo.id, repo.version)
        : reposApi.archive(repo.id, repo.version),
    onSuccess: () => {
      void qc.invalidateQueries({ queryKey: ['repo', repo.id] });
    },
  });

  const deleteMutation = useMutation({
    mutationFn: () => reposApi.delete(repo.id, repo.version),
    onSuccess: () => {
      setConfirmDelete(false);
      void qc.invalidateQueries({ queryKey: ['project-repos', projectId] });
      navigate(`/projects/${projectId}/repositories`);
    },
  });

  const canManage = can('project.manage');

  return (
    <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
      <section className="lg:col-span-7 lg:border-r border-[#E8E8E5] p-6">
        <div className="max-w-xl space-y-5">
          <div className="flex items-center justify-between">
            <div>
              <h2 className="text-sm font-semibold text-[#161615]">仓库基本设置</h2>
              <p className="text-xs text-[#8A8A84] mt-0.5">当前版本 v{repo.version}，自动携带 If-Match 校验。</p>
            </div>
            <StatusBadge state={repo.state} />
          </div>

          <form
            onSubmit={(e) => {
              e.preventDefault();
              updateMutation.mutate();
            }}
            className="space-y-4"
          >
            <ErrorAlert error={updateMutation.error} />
            {saved && (
              <div className="px-3 py-2 rounded-xl bg-[#F0FDF4] border border-[#BBF7D0] text-[#15803D] text-xs">
                仓库设置已保存
              </div>
            )}
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">仓库名称</label>
              <input
                disabled={!canManage}
                value={name}
                onChange={(e) => setName(e.target.value)}
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">Slug</label>
              <input
                disabled={!canManage}
                value={slug}
                onChange={(e) => setSlug(e.target.value)}
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">默认分支</label>
              <input
                disabled={!canManage}
                value={defaultBranch}
                onChange={(e) => setDefaultBranch(e.target.value)}
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">描述</label>
              <textarea
                rows={3}
                disabled={!canManage}
                value={description}
                onChange={(e) => setDescription(e.target.value)}
                className="w-full p-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            {canManage && (
              <Button type="submit" disabled={updateMutation.isPending}>
                {updateMutation.isPending ? '保存中...' : '保存变更'}
              </Button>
            )}
          </form>
        </div>
      </section>

      <aside className="lg:col-span-5 bg-[#F7F7F6]/60 p-6 space-y-5">
        <div className="text-xs font-semibold text-[#161615]">生命周期与危险操作</div>
        {!canManage ? (
          <p className="text-xs text-[#8A8A84]">仅工程管理员可执行归档或删除操作。</p>
        ) : (
          <div className="space-y-4">
            <ErrorAlert error={archiveMutation.error || deleteMutation.error} />
            <div className="p-4 bg-white border border-[#E8E8E5] rounded-xl flex items-center justify-between gap-4">
              <div>
                <div className="text-xs font-medium text-[#161615]">
                  {repo.state === 'archived' ? '恢复仓库' : '归档仓库'}
                </div>
                <div className="text-[11px] text-[#8A8A84] mt-0.5">
                  {repo.state === 'archived' ? '恢复为可读写状态' : '归档后变为只读，拒绝写入与推送'}
                </div>
              </div>
              <Button
                size="sm"
                variant="secondary"
                disabled={archiveMutation.isPending}
                onClick={() => archiveMutation.mutate()}
              >
                {repo.state === 'archived' ? '恢复' : '归档'}
              </Button>
            </div>

            <div className="p-4 bg-white border border-[#FECACA] rounded-xl flex items-center justify-between gap-4">
              <div>
                <div className="text-xs font-medium text-[#991B1B]">软删除仓库</div>
                <div className="text-[11px] text-[#8A8A84] mt-0.5">
                  移入回收站（trash/）并立即禁止访问；管理员可在回收站恢复，或通过 hub-admin repository purge 离线物理清理
                </div>
              </div>
              <Button
                size="sm"
                variant="danger"
                disabled={deleteMutation.isPending}
                onClick={() => setConfirmDelete(true)}
              >
                删除
              </Button>
            </div>
          </div>
        )}
      </aside>

      <ConfirmDialog
        open={confirmDelete}
        title={`软删除仓库：${repo.name}`}
        description="仓库将移入回收站（trash/）并立即禁止 API 与 Git 访问，管理员可在回收站恢复，或通过 hub-admin 离线物理清理。"
        confirmText={repo.slug}
        confirmLabel="确认删除仓库"
        isPending={deleteMutation.isPending}
        error={deleteMutation.error}
        onConfirm={() => deleteMutation.mutate()}
        onClose={() => setConfirmDelete(false)}
      />
    </div>
  );
}
