import React, { useState } from 'react';
import { useLocation, useNavigate } from 'react-router-dom';
import { FolderGit2 } from 'lucide-react';
import { useAuth } from '../../context/AuthContext';
import { Button, ErrorAlert } from '../../components/ui';

export function LoginPage() {
  const { login } = useAuth();
  const navigate = useNavigate();
  const location = useLocation();
  const from = (location.state as { from?: string } | null)?.from || '/';

  const [username, setUsername] = useState('');
  const [password, setPassword] = useState('');
  const [submitting, setSubmitting] = useState(false);
  const [error, setError] = useState<unknown>(null);

  const handleSubmit = async (e: React.FormEvent) => {
    e.preventDefault();
    setError(null);
    setSubmitting(true);
    try {
      await login(username.trim(), password);
      navigate(from, { replace: true });
    } catch (err) {
      setError(err);
    } finally {
      setSubmitting(false);
    }
  };

  return (
    <div className="min-h-screen flex items-center justify-center bg-[#F3F3F0] p-6">
      <div className="w-full max-w-sm bg-white border border-[#E8E8E5] rounded-xl p-7">
        <div className="flex items-center gap-2 mb-6">
          <FolderGit2 className="w-5 h-5 text-[#161615]" />
          <h1 className="text-base font-semibold text-[#161615]">Hub 研发工作台</h1>
        </div>

        <form onSubmit={handleSubmit} className="space-y-4">
          <ErrorAlert error={error} />

          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">用户名</label>
            <input
              type="text"
              required
              autoFocus
              value={username}
              onChange={(e) => setUsername(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
              placeholder="admin"
            />
          </div>

          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">密码</label>
            <input
              type="password"
              required
              value={password}
              onChange={(e) => setPassword(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
              placeholder="••••••••••••"
            />
          </div>

          <Button type="submit" disabled={submitting} className="w-full h-9">
            {submitting ? '登录中...' : '登录'}
          </Button>
        </form>
      </div>
    </div>
  );
}
