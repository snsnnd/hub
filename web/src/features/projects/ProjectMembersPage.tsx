import React, { useMemo, useState } from 'react';
import { useParams } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Plus, Trash2 } from 'lucide-react';
import { projectsApi } from '../../api/endpoints';
import type { ProjectRole } from '../../api/types';
import { useProjectContext } from './ProjectLayout';
import {
  Badge,
  Button,
  ConfirmDialog,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  formatTime,
} from '../../components/ui';

const ROLES: ProjectRole[] = ['owner', 'maintainer', 'developer', 'reporter', 'viewer'];

export function ProjectMembersPage() {
  const { projectId = '' } = useParams();
  const { can } = useProjectContext();
  const qc = useQueryClient();

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [openAdd, setOpenAdd] = useState(false);
  const [subjectType, setSubjectType] = useState<'user' | 'team' | 'service_account'>('user');
  const [subjectId, setSubjectId] = useState('');
  const [role, setRole] = useState<ProjectRole>('developer');
  const [revokeTarget, setRevokeTarget] = useState<{ id: string; version: number; subjectId: string; role: string } | null>(null);

  const { data, isLoading, error } = useQuery({
    queryKey: ['project-grants', projectId],
    queryFn: () => projectsApi.listGrants(projectId),
  });

  const grants = data?.items ?? [];
  const activeGrant = useMemo(
    () => grants.find((g) => g.id === selectedId) ?? grants[0] ?? null,
    [grants, selectedId]
  );

  const addMutation = useMutation({
    mutationFn: () =>
      projectsApi.createGrant(projectId, { subject_type: subjectType, subject_id: subjectId.trim(), role }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['project-grants', projectId] });
      setOpenAdd(false);
      setSelectedId(created.id);
      setSubjectId('');
    },
  });

  const delMutation = useMutation({
    mutationFn: ({ id, version }: { id: string; version: number }) => projectsApi.deleteGrant(id, version),
    onSuccess: () => {
      setRevokeTarget(null);
      void qc.invalidateQueries({ queryKey: ['project-grants', projectId] });
    },
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">成员与角色授权</h2>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{grants.length}</span>}
        </div>
        {can('project.manage') && (
          <Button size="sm" onClick={() => setOpenAdd(true)}>
            <Plus className="w-3.5 h-3.5" />
            添加授权
          </Button>
        )}
      </div>

      {(error || delMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error || delMutation.error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : grants.length === 0 ? (
        <EmptyState title="暂无授权记录" description="支持按用户、团队或 Agent Service Account 授予工程角色。" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-8 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">主体类型</th>
                  <th className="py-2 px-3 font-medium">主体 UUID</th>
                  <th className="py-2 px-3 font-medium">角色</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">授权时间</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {grants.map((g) => {
                  const selected = activeGrant?.id === g.id;
                  return (
                    <tr
                      key={g.id}
                      onClick={() => setSelectedId(g.id)}
                      className={`cursor-pointer transition-colors ${
                        selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-2.5 pl-6 pr-3">
                        <div className="flex items-center gap-2">
                          <span
                            className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                              selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          <Badge tone={g.subject_type === 'service_account' ? 'amber' : 'slate'}>
                            {g.subject_type}
                          </Badge>
                        </div>
                      </td>
                      <td className="py-2.5 px-3 font-mono text-xs text-[#161615]">{g.subject_id}</td>
                      <td className="py-2.5 px-3">
                        <Badge tone="blue">{g.role}</Badge>
                      </td>
                      <td className="py-2.5 pl-3 pr-6 text-right text-xs font-mono text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(g.created_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeGrant && (
              <>
                <div className="space-y-4">
                  <div className="flex items-center justify-between gap-2">
                    <Badge tone={activeGrant.subject_type === 'service_account' ? 'amber' : 'slate'}>
                      {activeGrant.subject_type}
                    </Badge>
                    <Badge tone="blue">{activeGrant.role}</Badge>
                  </div>

                  <div className="space-y-2 border-t border-[#E8E8E5] pt-4 text-xs">
                    <div className="text-[11px] font-medium text-[#8A8A84]">主体 UUID</div>
                    <div className="flex items-center justify-between gap-2 px-2.5 py-2 bg-white border border-[#E8E8E5] rounded-xl">
                      <code className="font-mono text-[11px] text-[#161615] truncate">
                        {activeGrant.subject_id}
                      </code>
                      <CopyButton text={activeGrant.subject_id} label="复制" />
                    </div>
                  </div>

                  <div className="text-[11px] text-[#52524E] leading-relaxed">
                    个人与团队授权取并集生效；Agent 服务账号仍受自身 Token Scope 与显式仓库绑定约束。
                  </div>
                </div>

                <div className="border-t border-[#E8E8E5] pt-4 flex items-center justify-between">
                  <span className="text-[11px] font-mono text-[#8A8A84] tabular-nums">
                    v{activeGrant.version}
                  </span>
                  {can('project.manage') && (
                    <Button
                      variant="danger"
                      size="sm"
                      disabled={delMutation.isPending}
                      onClick={() => setRevokeTarget({ id: activeGrant.id, version: activeGrant.version, subjectId: activeGrant.subject_id, role: activeGrant.role })}
                    >
                      <Trash2 className="w-3.5 h-3.5" />
                      撤销授权
                    </Button>
                  )}
                </div>
              </>
            )}
          </aside>
        </div>
      )}

      <Modal open={openAdd} title="添加工程角色授权" onClose={() => setOpenAdd(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            addMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={addMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">主体类型</label>
            <select
              value={subjectType}
              onChange={(e) => setSubjectType(e.target.value as 'user' | 'team' | 'service_account')}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm bg-white focus:outline-none focus:border-[#0B63CE]"
            >
              <option value="user">用户 (user)</option>
              <option value="team">团队 (team)</option>
              <option value="service_account">Agent 服务账号 (service_account)</option>
            </select>
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">主体 UUID</label>
            <input
              required
              value={subjectId}
              onChange={(e) => setSubjectId(e.target.value)}
              placeholder="xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">角色</label>
            <select
              value={role}
              onChange={(e) => setRole(e.target.value as ProjectRole)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm bg-white focus:outline-none focus:border-[#0B63CE]"
            >
              {ROLES.map((r) => (
                <option key={r} value={r}>
                  {r}
                </option>
              ))}
            </select>
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenAdd(false)}>
              取消
            </Button>
            <Button type="submit" disabled={addMutation.isPending}>
              {addMutation.isPending ? '提交中...' : '确认授权'}
            </Button>
          </div>
        </form>
      </Modal>

      <ConfirmDialog
        open={Boolean(revokeTarget)}
        title="撤销工程授权"
        description={`确认撤销主体 ${revokeTarget?.subjectId || ''} 的 ${revokeTarget?.role || ''} 角色授权？`}
        confirmLabel="确认撤销"
        isPending={delMutation.isPending}
        error={delMutation.error}
        onConfirm={() => {
          if (revokeTarget) delMutation.mutate({ id: revokeTarget.id, version: revokeTarget.version });
        }}
        onClose={() => setRevokeTarget(null)}
      />
    </div>
  );
}
