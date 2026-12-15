import React, { useState } from 'react';
import { authApi } from '../../api/endpoints';
import { useAuth } from '../../context/AuthContext';
import { Badge, Button, CopyButton, ErrorAlert, formatTime } from '../../components/ui';

export function ProfilePage() {
  const { user, logout } = useAuth();
  const [currentPassword, setCurrentPassword] = useState('');
  const [newPassword, setNewPassword] = useState('');
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState<unknown>(null);
  const [done, setDone] = useState(false);

  const onChangePassword = async (e: React.FormEvent) => {
    e.preventDefault();
    setError(null);
    setSaving(true);
    try {
      await authApi.changePassword(currentPassword, newPassword);
      setDone(true);
      setTimeout(() => void logout(), 1200);
    } catch (err) {
      setError(err);
    } finally {
      setSaving(false);
    }
  };

  if (!user) return null;

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] bg-white">
        <h1 className="text-[15px] font-semibold text-[#161615]">个人设置</h1>
      </div>

      <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
        <section className="lg:col-span-7 lg:border-r border-[#E8E8E5] p-6">
          <div className="max-w-md space-y-5">
            <div>
              <h2 className="text-sm font-semibold text-[#161615]">修改登录密码</h2>
              <p className="text-xs text-[#8A8A84] mt-0.5">
                新密码长度需为 12–1024 字节，修改后将撤销全部现有会话并重新登录。
              </p>
            </div>

            <form onSubmit={onChangePassword} className="space-y-4">
              <ErrorAlert error={error} />
              {done && (
                <div className="px-3 py-2 rounded-xl bg-[#F0FDF4] border border-[#BBF7D0] text-[#15803D] text-xs">
                  密码已更新，正在退出重新登录...
                </div>
              )}
              <div>
                <label className="block text-xs font-medium text-[#52524E] mb-1">当前密码</label>
                <input
                  type="password"
                  required
                  value={currentPassword}
                  onChange={(e) => setCurrentPassword(e.target.value)}
                  className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
                />
              </div>
              <div>
                <label className="block text-xs font-medium text-[#52524E] mb-1">新密码（至少 12 位）</label>
                <input
                  type="password"
                  required
                  minLength={12}
                  value={newPassword}
                  onChange={(e) => setNewPassword(e.target.value)}
                  className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
                />
              </div>
              <Button type="submit" disabled={saving}>
                {saving ? '提交中...' : '更新密码'}
              </Button>
            </form>
          </div>
        </section>

        <aside className="lg:col-span-5 bg-[#F7F7F6]/60 p-6 space-y-4 text-xs">
          <div className="flex items-center justify-between">
            <span className="text-sm font-semibold text-[#161615]">{user.username}</span>
            {user.is_admin ? <Badge tone="blue">系统管理员</Badge> : <Badge>普通成员</Badge>}
          </div>

          <div className="border-t border-[#E8E8E5] pt-4 space-y-2.5 font-mono text-[11px] text-[#52524E]">
            <div className="space-y-1">
              <div className="text-[#8A8A84]">用户 UUID</div>
              <div className="flex items-center justify-between gap-2 px-2.5 py-1.5 bg-white border border-[#E8E8E5] rounded-xl">
                <code className="truncate text-[#161615]">{user.id}</code>
                <CopyButton text={user.id} label="复制" />
              </div>
            </div>
            <div className="flex justify-between gap-2 pt-1">
              <span className="text-[#8A8A84]">创建时间</span>
              <span className="tabular-nums">{formatTime(user.created_at)}</span>
            </div>
          </div>
        </aside>
      </div>
    </div>
  );
}
