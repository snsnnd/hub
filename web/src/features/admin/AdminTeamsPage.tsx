import React, { useMemo, useState } from 'react';
import { keepPreviousData, useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Plus, Trash2, UserPlus } from 'lucide-react';
import { adminApi } from '../../api/endpoints';
import type { Team } from '../../api/types';
import {
  Badge,
  Button,
  ConfirmDialog,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  SearchInput,
  useDebouncedValue,
} from '../../components/ui';

export function AdminTeamsPage() {
  const qc = useQueryClient();
  const [searchText, setSearchText] = useState('');
  const debouncedQ = useDebouncedValue(searchText, 220);

  const [openCreate, setOpenCreate] = useState(false);
  const [name, setName] = useState('');
  const [description, setDescription] = useState('');

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [memberUserId, setMemberUserId] = useState('');
  const [memberRole, setMemberRole] = useState<'owner' | 'member'>('member');
  const [deleteTeamTarget, setDeleteTeamTarget] = useState<Team | null>(null);
  const [removeMemberTarget, setRemoveMemberTarget] = useState<{ userId: string; label: string } | null>(null);

  const teamsQuery = useQuery({
    queryKey: ['admin-teams', debouncedQ],
    queryFn: () => adminApi.listTeams({ q: debouncedQ }),
    placeholderData: keepPreviousData,
  });

  const teams = useMemo(() => {
    const raw = teamsQuery.data?.items ?? [];
    const q = debouncedQ.trim().toLowerCase();
    if (!q) return raw;
    return raw.filter(
      (t) =>
        t.name.toLowerCase().includes(q) ||
        (t.description || '').toLowerCase().includes(q) ||
        t.id.toLowerCase().includes(q)
    );
  }, [teamsQuery.data?.items, debouncedQ]);

  const selectedTeam = useMemo(
    () => teams.find((t) => t.id === selectedId) ?? teams[0] ?? null,
    [teams, selectedId]
  );

  const membersQuery = useQuery({
    queryKey: ['admin-team-members', selectedTeam?.id],
    queryFn: () => adminApi.listTeamMembers(selectedTeam!.id),
    enabled: Boolean(selectedTeam),
  });

  const createMutation = useMutation({
    mutationFn: () => adminApi.createTeam({ name: name.trim(), description: description.trim() }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['admin-teams'] });
      setOpenCreate(false);
      setSelectedId(created.id);
      setName('');
      setDescription('');
    },
  });

  const deleteMutation = useMutation({
    mutationFn: (t: Team) => adminApi.deleteTeam(t.id, t.version),
    onSuccess: () => {
      setDeleteTeamTarget(null);
      void qc.invalidateQueries({ queryKey: ['admin-teams'] });
      setSelectedId(null);
    },
  });

  const addMemberMutation = useMutation({
    mutationFn: () => adminApi.putTeamMember(selectedTeam!.id, memberUserId.trim(), memberRole),
    onSuccess: () => {
      setMemberUserId('');
      void qc.invalidateQueries({ queryKey: ['admin-teams'] });
      void qc.invalidateQueries({ queryKey: ['admin-team-members', selectedTeam?.id] });
    },
  });

  const removeMemberMutation = useMutation({
    mutationFn: (userId: string) => adminApi.removeTeamMember(selectedTeam!.id, userId),
    onSuccess: () => {
      setRemoveMemberTarget(null);
      void qc.invalidateQueries({ queryKey: ['admin-teams'] });
      void qc.invalidateQueries({ queryKey: ['admin-team-members', selectedTeam?.id] });
    },
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-3 bg-white">
        <div className="flex items-center gap-2.5">
          <h1 className="text-[15px] font-semibold text-[#161615]">团队成员</h1>
          {teamsQuery.data && (
            <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{teams.length}</span>
          )}
        </div>
        <div className="flex items-center gap-2.5">
          <SearchInput
            value={searchText}
            onChange={setSearchText}
            placeholder="搜索团队名称或描述..."
            className="w-56"
          />
          <Button size="sm" onClick={() => setOpenCreate(true)}>
            <Plus className="w-3.5 h-3.5" />
            新建团队
          </Button>
        </div>
      </div>

      {(teamsQuery.error || deleteMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={teamsQuery.error || deleteMutation.error} />
        </div>
      )}

      {teamsQuery.isLoading ? (
        <LoadingBlock />
      ) : teams.length === 0 ? (
        <div className="p-6">
          <EmptyState
            title={debouncedQ.trim() ? '未找到匹配的团队' : '暂无团队'}
            description={debouncedQ.trim() ? '请尝试调整搜索关键词。' : undefined}
            action={
              debouncedQ.trim() ? (
                <Button size="sm" variant="secondary" onClick={() => setSearchText('')}>
                  清空搜索
                </Button>
              ) : undefined
            }
          />
        </div>
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-5 lg:border-r border-[#E8E8E5] divide-y divide-[#E8E8E5] overflow-y-auto">
            {teams.map((t) => {
              const selected = selectedTeam?.id === t.id;
              return (
                <div
                  key={t.id}
                  onClick={() => setSelectedId(t.id)}
                  className={`px-6 py-3.5 cursor-pointer flex items-center justify-between gap-2 transition-colors ${
                    selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                  }`}
                >
                  <div className="flex items-center gap-2 min-w-0">
                    <span
                      className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                        selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                      }`}
                    />
                    <div className="min-w-0">
                      <div className="font-medium text-sm text-[#161615] truncate">{t.name}</div>
                      {t.description && <div className="text-xs text-[#8A8A84] truncate">{t.description}</div>}
                    </div>
                  </div>
                  <div className="flex items-center gap-1 shrink-0" onClick={(e) => e.stopPropagation()}>
                    <CopyButton text={t.id} label="ID" />
                  </div>
                </div>
              );
            })}
          </div>

          <section className="lg:col-span-7 p-6 bg-white flex flex-col justify-between gap-6">
            {selectedTeam && (
              <>
                <div className="space-y-5">
                  <div className="flex items-center justify-between border-b border-[#E8E8E5] pb-3">
                    <div>
                      <h2 className="text-sm font-semibold text-[#161615]">{selectedTeam.name}</h2>
                      <div className="text-[11px] font-mono text-[#8A8A84] mt-0.5">{selectedTeam.id}</div>
                    </div>
                    <Button
                      size="sm"
                      variant="danger"
                      onClick={() => setDeleteTeamTarget(selectedTeam)}
                    >
                      <Trash2 className="w-3.5 h-3.5" />
                      删除团队
                    </Button>
                  </div>

                  <ErrorAlert error={membersQuery.error || addMemberMutation.error || removeMemberMutation.error} />

                  <form
                    onSubmit={(e) => {
                      e.preventDefault();
                      addMemberMutation.mutate();
                    }}
                    className="flex flex-wrap gap-2"
                  >
                    <input
                      required
                      value={memberUserId}
                      onChange={(e) => setMemberUserId(e.target.value)}
                      placeholder="输入用户 UUID"
                      className="flex-1 min-w-[200px] h-8 px-3 border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
                    />
                    <select
                      value={memberRole}
                      onChange={(e) => setMemberRole(e.target.value as 'owner' | 'member')}
                      className="h-8 px-2.5 border border-[#D4D4CF] rounded-xl text-xs bg-white"
                    >
                      <option value="member">member</option>
                      <option value="owner">owner</option>
                    </select>
                    <Button type="submit" size="sm" disabled={addMemberMutation.isPending}>
                      <UserPlus className="w-3.5 h-3.5" />
                      添加成员
                    </Button>
                  </form>

                  {membersQuery.isLoading ? (
                    <LoadingBlock />
                  ) : (
                    <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl">
                      {(membersQuery.data?.items || []).length === 0 ? (
                        <div className="px-4 py-6 text-center text-xs text-[#8A8A84]">该团队暂无成员</div>
                      ) : (
                        (membersQuery.data?.items || []).map((m) => (
                          <div key={m.user_id} className="px-3.5 py-2.5 flex items-center justify-between text-xs">
                            <span className="font-mono text-[#161615]">{m.username || m.user_id}</span>
                            <div className="flex items-center gap-2">
                              <Badge tone={m.role === 'owner' ? 'blue' : 'slate'}>{m.role}</Badge>
                              <Button
                                size="sm"
                                variant="ghost"
                                onClick={() => setRemoveMemberTarget({ userId: m.user_id, label: m.username || m.user_id })}
                              >
                                <Trash2 className="w-3.5 h-3.5 text-[#C81E1E]" />
                              </Button>
                            </div>
                          </div>
                        ))
                      )}
                    </div>
                  )}
                </div>
              </>
            )}
          </section>
        </div>
      )}

      <Modal open={openCreate} title="新建团队" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">团队名称</label>
            <input
              required
              value={name}
              onChange={(e) => setName(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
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
              创建
            </Button>
          </div>
        </form>
      </Modal>

      <ConfirmDialog
        open={Boolean(deleteTeamTarget)}
        title={`删除团队：${deleteTeamTarget?.name || ''}`}
        description="删除团队将同时移除团队成员关系与关联的工程授权。"
        confirmLabel="确认删除团队"
        isPending={deleteMutation.isPending}
        error={deleteMutation.error}
        onConfirm={() => {
          if (deleteTeamTarget) deleteMutation.mutate(deleteTeamTarget);
        }}
        onClose={() => setDeleteTeamTarget(null)}
      />

      <ConfirmDialog
        open={Boolean(removeMemberTarget)}
        title="移除团队成员"
        description={`确认将成员 ${removeMemberTarget?.label || ''} 从当前团队移除？`}
        confirmLabel="确认移除"
        isPending={removeMemberMutation.isPending}
        error={removeMemberMutation.error}
        onConfirm={() => {
          if (removeMemberTarget) removeMemberMutation.mutate(removeMemberTarget.userId);
        }}
        onClose={() => setRemoveMemberTarget(null)}
      />
    </div>
  );
}
