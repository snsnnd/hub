import React, { useState } from 'react';
import { useNavigate } from 'react-router-dom';
import { useMutation, useQueryClient } from '@tanstack/react-query';
import { Trash2 } from 'lucide-react';
import { projectsApi } from '../../api/endpoints';
import { useProjectContext } from './ProjectLayout';
import { Button, ConfirmDialog, CopyButton, ErrorAlert, formatTime } from '../../components/ui';

export function ProjectSettingsPage() {
  const { project, can } = useProjectContext();
  const qc = useQueryClient();
  const navigate = useNavigate();

  const [name, setName] = useState(project.name);
  const [description, setDescription] = useState(project.description);
  const [saved, setSaved] = useState(false);
  const [confirmDelete, setConfirmDelete] = useState(false);

  const updateMutation = useMutation({
    mutationFn: () =>
      projectsApi.update(project.id, project.version, {
        name: name.trim(),
        description: description.trim(),
      }),
    onSuccess: () => {
      setSaved(true);
      void qc.invalidateQueries({ queryKey: ['project', project.id] });
      void qc.invalidateQueries({ queryKey: ['projects'] });
      setTimeout(() => setSaved(false), 2000);
    },
  });

  const deleteMutation = useMutation({
    mutationFn: () => projectsApi.delete(project.id, project.version),
    onSuccess: () => {
      setConfirmDelete(false);
      void qc.invalidateQueries({ queryKey: ['projects'] });
      navigate('/projects');
    },
  });

  const canManage = can('project.manage');

  return (
    <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
      <section className="lg:col-span-8 lg:border-r border-[#E8E8E5] p-6">
        <div className="max-w-xl space-y-5">
          <div>
            <h2 className="text-sm font-semibold text-[#161615]">工程设置</h2>
            <p className="text-xs text-[#8A8A84] mt-0.5">保存时自动携带 If-Match 乐观锁校验。</p>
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
                工程信息已保存
              </div>
            )}
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">Slug（只读）</label>
              <input
                disabled
                value={project.slug}
                className="w-full h-9 px-3 border border-[#E8E8E5] bg-[#F7F7F6] rounded-xl text-sm font-mono text-[#8A8A84]"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">工程名称</label>
              <input
                required
                disabled={!canManage}
                value={name}
                onChange={(e) => setName(e.target.value)}
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">工程描述</label>
              <textarea
                rows={4}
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

      <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 space-y-6 text-xs">
        <div className="space-y-3">
          <div className="text-[11px] font-medium text-[#8A8A84]">元数据</div>
          <div className="space-y-2 font-mono text-[11px] text-[#52524E] border-t border-[#E8E8E5] pt-3">
            <div className="flex justify-between gap-2">
              <span className="text-[#8A8A84]">乐观锁版本</span>
              <span className="tabular-nums">v{project.version}</span>
            </div>
            <div className="flex justify-between gap-2">
              <span className="text-[#8A8A84]">创建时间</span>
              <span className="tabular-nums">{formatTime(project.created_at)}</span>
            </div>
            <div className="space-y-1 pt-1">
              <div className="text-[#8A8A84]">UUID</div>
              <div className="flex items-center justify-between gap-2 px-2.5 py-1.5 bg-white border border-[#E8E8E5] rounded-xl">
                <code className="truncate text-[#161615]">{project.id}</code>
                <CopyButton text={project.id} label="复制" />
              </div>
            </div>
          </div>
        </div>

        {canManage && (
          <div className="space-y-3 border-t border-[#E8E8E5] pt-5">
            <div className="text-[11px] font-semibold text-[#991B1B]">危险操作</div>
            <ErrorAlert error={deleteMutation.error} />
            <div className="p-4 bg-white border border-[#FECACA] rounded-xl space-y-3">
              <div>
                <div className="text-xs font-medium text-[#991B1B]">软删除工程</div>
                <p className="text-[11px] text-[#8A8A84] mt-1 leading-relaxed">
                  仅当工程内所有活跃 Git 仓库和部署环境都已删除后，才允许删除工程。删除后工程将从列表隐藏。
                </p>
              </div>
              <Button
                size="sm"
                variant="danger"
                disabled={deleteMutation.isPending}
                onClick={() => setConfirmDelete(true)}
              >
                <Trash2 className="w-3.5 h-3.5" />
                {deleteMutation.isPending ? '删除中...' : '删除工程'}
              </Button>
            </div>
          </div>
        )}
      </aside>

      <ConfirmDialog
        open={confirmDelete}
        title={`软删除工程：${project.name}`}
        description="删除后工程将从列表隐藏。请确保工程内已无活跃仓库、回收站仓库和部署环境，否则服务端将拒绝删除。"
        confirmText={project.slug}
        confirmLabel="确认删除工程"
        isPending={deleteMutation.isPending}
        error={deleteMutation.error}
        onConfirm={() => deleteMutation.mutate()}
        onClose={() => setConfirmDelete(false)}
      />
    </div>
  );
}
