import React, { useState } from 'react';
import { useMutation, useQueryClient } from '@tanstack/react-query';
import { projectsApi } from '../../api/endpoints';
import { useProjectContext } from './ProjectLayout';
import { Button, ErrorAlert, formatTime } from '../../components/ui';

export function ProjectSettingsPage() {
  const { project, can } = useProjectContext();
  const qc = useQueryClient();

  const [name, setName] = useState(project.name);
  const [description, setDescription] = useState(project.description);
  const [saved, setSaved] = useState(false);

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
                disabled={!can('project.manage')}
                value={name}
                onChange={(e) => setName(e.target.value)}
                className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">工程描述</label>
              <textarea
                rows={4}
                disabled={!can('project.manage')}
                value={description}
                onChange={(e) => setDescription(e.target.value)}
                className="w-full p-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6]"
              />
            </div>
            {can('project.manage') && (
              <Button type="submit" disabled={updateMutation.isPending}>
                {updateMutation.isPending ? '保存中...' : '保存变更'}
              </Button>
            )}
          </form>
        </div>
      </section>

      <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 space-y-3 text-xs">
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
          <div className="flex justify-between gap-2">
            <span className="text-[#8A8A84]">UUID</span>
            <span className="truncate max-w-[180px]">{project.id}</span>
          </div>
        </div>
      </aside>
    </div>
  );
}
