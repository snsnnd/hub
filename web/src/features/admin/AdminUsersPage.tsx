import React, { useMemo, useState } from 'react';
import { keepPreviousData, useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Archive, KeyRound, LogOut, Plus, Trash2 } from 'lucide-react';
import { adminApi } from '../../api/endpoints';
import type { User } from '../../api/types';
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
  StatusBadge,
  formatTime,
  useDebouncedValue,
} from '../../components/ui';

function getUserState(u: User): 'ready' | 'disabled' | 'deleted' {
  if (u.deleted) return 'deleted';
  return u.active ? 'ready' : 'disabled';
}

export function AdminUsersPage() {
  const qc = useQueryClient();
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [searchText, setSearchText] = useState('');
  const [showDeleted, setShowDeleted] = useState(false);
  const debouncedQ = useDebouncedValue(searchText, 220);

  const [openCreate, setOpenCreate] = useState(false);
  const [username, setUsername] = useState('');
  const [password, setPassword] = useState('');
  const [isAdmin, setIsAdmin] = useState(false);

  const [resetTarget, setResetTarget] = useState<User | null>(null);
  const [deleteTarget, setDeleteTarget] = useState<User | null>(null);
  const [resetPwd, setResetPwd] = useState('');

  const { data, isLoading, error } = useQuery({
    queryKey: ['admin-users', debouncedQ, showDeleted],
    queryFn: () => adminApi.listUsers({ q: debouncedQ, includeDeleted: showDeleted }),
    placeholderData: keepPreviousData,
  });

  const users = useMemo(() => {
    const raw = data?.items ?? [];
    const q = debouncedQ.trim().toLowerCase();
    return raw.filter((u) => {
      if (!showDeleted && u.deleted) return false;
      if (!q) return true;
      return u.username.toLowerCase().includes(q) || u.id.toLowerCase().includes(q);
    });
  }, [data?.items, debouncedQ, showDeleted]);

  const activeUser = useMemo(
    () => users.find((u) => u.id === selectedId) ?? users[0] ?? null,
    [users, selectedId]
  );

  const createMutation = useMutation({
    mutationFn: async () => {
      const created = await adminApi.createUser({ username: username.trim(), password });
      return isAdmin
        ? adminApi.updateUser(created.id, created.version, { is_admin: true })
        : created;
    },
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['admin-users'] });
      setOpenCreate(false);
      setSelectedId(created.id);
      setUsername('');
      setPassword('');
      setIsAdmin(false);
    },
  });

  const toggleActive = useMutation({
    mutationFn: (u: User) => adminApi.updateUser(u.id, u.version, { active: !u.active }),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['admin-users'] }),
  });

  const revokeMutation = useMutation({
    mutationFn: (user: User) => adminApi.revokeUserSessions(user.id, user.version),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['admin-users'] }),
  });

  const resetPwdMutation = useMutation({
    mutationFn: () => adminApi.resetUserPassword(resetTarget!.id, resetTarget!.version, resetPwd),
    onSuccess: () => {
      setResetTarget(null);
      setResetPwd('');
      void qc.invalidateQueries({ queryKey: ['admin-users'] });
    },
  });

  const deleteMutation = useMutation({
    mutationFn: (u: User) => adminApi.deleteUser(u.id, u.version),
    onSuccess: () => {
      setDeleteTarget(null);
      void qc.invalidateQueries({ queryKey: ['admin-users'] });
    },
  });

  const restoreMutation = useMutation({
    mutationFn: (u: User) => adminApi.restoreUser(u.id, u.version),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['admin-users'] }),
  });

  const purgeMutation = useMutation({
    mutationFn: (u: User) => adminApi.permanentDeleteUser(u.id),
    onSuccess: () => {
      setDeleteTarget(null);
      setSelectedId(null);
      void qc.invalidateQueries({ queryKey: ['admin-users'] });
    },
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-3 bg-white">
        <div className="flex items-center gap-2.5">
          <h1 className="text-[15px] font-semibold text-[#161615]">用户账号</h1>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{users.length}</span>}
        </div>
        <div className="flex flex-wrap items-center gap-3">
          <SearchInput
            value={searchText}
            onChange={setSearchText}
            placeholder="搜索用户名..."
            className="w-52"
          />
          <label className="inline-flex items-center gap-1.5 text-xs text-[#52524E] cursor-pointer select-none">
            <input
              type="checkbox"
              checked={showDeleted}
              onChange={(e) => setShowDeleted(e.target.checked)}
              className="rounded border-[#D4D4CF] text-[#18181B] focus:ring-[#0B63CE]"
            />
            <span>显示已删除</span>
          </label>
          <Button size="sm" onClick={() => setOpenCreate(true)}>
            <Plus className="w-3.5 h-3.5" />
            新建用户
          </Button>
        </div>
      </div>

      {(error || toggleActive.error || revokeMutation.error || deleteMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error || toggleActive.error || revokeMutation.error || deleteMutation.error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : users.length === 0 ? (
        <div className="p-6">
          <EmptyState
            title={debouncedQ.trim() ? '未找到匹配的账号' : '暂无可见账号'}
            description={
              debouncedQ.trim()
                ? '请尝试更换用户名关键字，或勾选「显示已删除」查看历史注销账号。'
                : '可点击右上角新建用户，或勾选「显示已删除」查看历史账号记录。'
            }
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
          <div className="lg:col-span-8 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">用户名</th>
                  <th className="py-2 px-3 font-medium">角色</th>
                  <th className="py-2 px-3 font-medium">状态</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">创建时间</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {users.map((u) => {
                  const selected = activeUser?.id === u.id;
                  const state = getUserState(u);
                  return (
                    <tr
                      key={u.id}
                      onClick={() => setSelectedId(u.id)}
                      className={`cursor-pointer transition-colors ${
                        u.deleted
                          ? selected
                            ? 'bg-[#EFEFEC] opacity-75'
                            : 'bg-[#F7F7F6]/60 opacity-60 hover:opacity-80'
                          : selected
                            ? 'bg-[#F2F2EE]'
                            : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-2.5 pl-6 pr-3">
                        <div className="flex items-center gap-2">
                          <span
                            className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                              selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          <span
                            className={`font-medium ${
                              u.deleted ? 'text-[#8A8A84] line-through' : 'text-[#161615]'
                            }`}
                          >
                            {u.username}
                          </span>
                        </div>
                      </td>
                      <td className="py-2.5 px-3">
                        {u.is_admin ? <Badge tone="blue">admin</Badge> : <Badge>member</Badge>}
                      </td>
                      <td className="py-2.5 px-3">
                        <StatusBadge state={state} />
                      </td>
                      <td className="py-2.5 pl-3 pr-6 text-right font-mono text-xs text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(u.created_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeUser && (
              <>
                <div className="space-y-4">
                  <div className="flex items-center justify-between gap-2">
                    <h3
                      className={`text-base font-semibold ${
                        activeUser.deleted ? 'text-[#8A8A84] line-through' : 'text-[#161615]'
                      }`}
                    >
                      {activeUser.username}
                    </h3>
                    <StatusBadge state={getUserState(activeUser)} />
                  </div>

                  <div className="border-t border-[#E8E8E5] pt-4 space-y-2 text-[11px] font-mono text-[#52524E]">
                    <div className="space-y-1">
                      <div className="text-[#8A8A84]">UUID</div>
                      <div className="flex items-center justify-between gap-2 px-2.5 py-1.5 bg-white border border-[#E8E8E5] rounded-xl">
                        <code className="truncate text-[#161615]">{activeUser.id}</code>
                        <CopyButton text={activeUser.id} label="复制" />
                      </div>
                    </div>
                    <div className="flex justify-between gap-2 pt-1">
                      <span className="text-[#8A8A84]">乐观锁版本</span>
                      <span className="tabular-nums">v{activeUser.version}</span>
                    </div>
                    <div className="flex justify-between gap-2">
                      <span className="text-[#8A8A84]">创建时间</span>
                      <span className="tabular-nums">{formatTime(activeUser.created_at)}</span>
                    </div>
                  </div>

                  <div className="border-t border-[#E8E8E5] pt-4 space-y-2">
                    <div className="text-[11px] font-medium text-[#8A8A84]">账号治理</div>
                    {activeUser.deleted ? (
                      <div className="space-y-2">
                        <div className="flex items-start gap-2 px-3 py-2.5 rounded-xl bg-white border border-[#E5E5E1] text-xs text-[#52524E] leading-relaxed">
                          <Archive className="w-3.5 h-3.5 mt-0.5 shrink-0 text-[#8A8A84]" />
                          <span>账号已软删除；恢复后保持停用，管理员需要重置密码并显式启用。</span>
                        </div>
                        <Button size="sm" variant="secondary" onClick={() => restoreMutation.mutate(activeUser)}>
                          恢复用户
                        </Button>
                      </div>
                    ) : (
                      <div className="flex flex-wrap gap-2">
                        <Button size="sm" variant="secondary" onClick={() => toggleActive.mutate(activeUser)}>
                          {activeUser.active ? '停用账号' : '启用账号'}
                        </Button>
                        <Button size="sm" variant="secondary" onClick={() => setResetTarget(activeUser)}>
                          <KeyRound className="w-3.5 h-3.5" />
                          重置密码
                        </Button>
                        <Button size="sm" variant="secondary" onClick={() => revokeMutation.mutate(activeUser)}>
                          <LogOut className="w-3.5 h-3.5" />
                          撤销会话
                        </Button>
                      </div>
                    )}
                  </div>
                </div>

                <div className="border-t border-[#E8E8E5] pt-4 flex justify-end">
                  <Button size="sm" variant="danger" onClick={() => setDeleteTarget(activeUser)}>
                    <Trash2 className="w-3.5 h-3.5" />
                    {activeUser.deleted ? '永久删除用户' : '软删除用户'}
                  </Button>
                </div>
              </>
            )}
          </aside>
        </div>
      )}

      <Modal open={openCreate} title="新建本地用户" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">用户名（3–64 字符）</label>
            <input
              required
              minLength={3}
              value={username}
              onChange={(e) => setUsername(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">初始密码（至少 12 位）</label>
            <input
              required
              type="password"
              minLength={12}
              value={password}
              onChange={(e) => setPassword(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <label className="flex items-center gap-2 text-xs text-[#161615]">
            <input type="checkbox" checked={isAdmin} onChange={(e) => setIsAdmin(e.target.checked)} />
            授予系统管理员权限
          </label>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              创建用户
            </Button>
          </div>
        </form>
      </Modal>

      <Modal
        open={Boolean(resetTarget)}
        title={`重置密码：${resetTarget?.username || ''}`}
        onClose={() => setResetTarget(null)}
      >
        <form
          onSubmit={(e) => {
            e.preventDefault();
            resetPwdMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={resetPwdMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">新密码（至少 12 位）</label>
            <input
              required
              type="password"
              minLength={12}
              value={resetPwd}
              onChange={(e) => setResetPwd(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setResetTarget(null)}>
              取消
            </Button>
            <Button type="submit" disabled={resetPwdMutation.isPending}>
              确认重置
            </Button>
          </div>
        </form>
      </Modal>

      <ConfirmDialog
        open={Boolean(deleteTarget)}
        title={`${deleteTarget?.deleted ? '永久删除' : '软删除'}用户：${deleteTarget?.username || ''}`}
        description={deleteTarget?.deleted ? '永久删除后无法恢复；用户名将可重新使用。' : '软删除后将清除密码、团队关系和直接授权，可从已删除列表恢复为停用状态。'}
        confirmText={deleteTarget?.username}
        confirmLabel={deleteTarget?.deleted ? '确认永久删除' : '确认软删除'}
        isPending={deleteMutation.isPending || purgeMutation.isPending}
        error={deleteMutation.error || purgeMutation.error}
        onConfirm={() => {
          if (deleteTarget) (deleteTarget.deleted ? purgeMutation : deleteMutation).mutate(deleteTarget);
        }}
        onClose={() => setDeleteTarget(null)}
      />
    </div>
  );
}
