import React, { useMemo, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { KeyRound, Plus, RefreshCw, Trash2 } from 'lucide-react';
import { adminApi } from '../../api/endpoints';
import type { AgentScope } from '../../api/types';
import {
  Badge,
  Button,
  ConfirmDialog,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  OneTimeSecretDialog,
  StatusBadge,
  formatTime,
} from '../../components/ui';

const ALL_SCOPES: AgentScope[] = [
  'project.read',
  'repository.read',
  'repository.write',
  'repository.refs.manage',
  'job.read',
  'job.run',
  'job.cancel',
  'artifact.read',
  'attachment.read',
  'attachment.write',
];

export function AdminServiceAccountsPage() {
  const qc = useQueryClient();
  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [openCreateSa, setOpenCreateSa] = useState(false);
  const [saName, setSaName] = useState('');
  const [saDesc, setSaDesc] = useState('');

  const [openCreateToken, setOpenCreateToken] = useState(false);
  const [tokenName, setTokenName] = useState('');
  const [scopes, setScopes] = useState<AgentScope[]>(['project.read', 'repository.read']);
  const [repoIdsInput, setRepoIdsInput] = useState('');
  const [expiresDays, setExpiresDays] = useState(30);
  const [neverExpires, setNeverExpires] = useState(false);
  const [secretToken, setSecretToken] = useState<string | null>(null);
  const [revokeTarget, setRevokeTarget] = useState<{ id: string; name: string } | null>(null);
  const [purgeSa, setPurgeSa] = useState(false);

  const saQuery = useQuery({
    queryKey: ['admin-service-accounts'],
    queryFn: () => adminApi.listServiceAccounts(),
  });

  const accounts = saQuery.data?.items ?? [];
  const selectedSa = useMemo(
    () => accounts.find((s) => s.id === selectedId) ?? accounts[0] ?? null,
    [accounts, selectedId]
  );

  const tokensQuery = useQuery({
    queryKey: ['admin-sa-tokens', selectedSa?.id],
    queryFn: () => adminApi.listAgentTokens(selectedSa!.id),
    enabled: Boolean(selectedSa),
  });

  const createSaMutation = useMutation({
    mutationFn: () => adminApi.createServiceAccount({ name: saName.trim(), description: saDesc.trim() }),
    onSuccess: (sa) => {
      void qc.invalidateQueries({ queryKey: ['admin-service-accounts'] });
      setOpenCreateSa(false);
      setSaName('');
      setSaDesc('');
      setSelectedId(sa.id);
    },
  });

  const createTokenMutation = useMutation({
    mutationFn: () => {
      const repoIds = repoIdsInput
        .split(',')
        .map((s) => s.trim())
        .filter(Boolean);
      return adminApi.createAgentToken(selectedSa!.id, {
        name: tokenName.trim(),
        scopes,
        repository_ids: repoIds.length ? repoIds : undefined,
        expires_in_days: neverExpires ? 0 : Number(expiresDays),
        never_expires: neverExpires,
      });
    },
    onSuccess: (created) => {
      setOpenCreateToken(false);
      setTokenName('');
      setSecretToken(created.access_token);
      void qc.invalidateQueries({ queryKey: ['admin-sa-tokens', selectedSa?.id] });
    },
  });

  const rotateTokenMutation = useMutation({
    mutationFn: (tokenId: string) => adminApi.rotateAgentToken(selectedSa!.id, tokenId, selectedSa!.version),
    onSuccess: (created) => {
      setSecretToken(created.access_token);
      void qc.invalidateQueries({ queryKey: ['admin-service-accounts'] });
      void qc.invalidateQueries({ queryKey: ['admin-sa-tokens', selectedSa?.id] });
    },
  });

  const deleteTokenMutation = useMutation({
    mutationFn: (tokenId: string) => adminApi.deleteAgentToken(selectedSa!.id, tokenId),
    onSuccess: () => {
      setRevokeTarget(null);
      void qc.invalidateQueries({ queryKey: ['admin-sa-tokens', selectedSa?.id] });
    },
  });

  const lifecycleMutation = useMutation({
    mutationFn: () => selectedSa!.active
      ? adminApi.updateServiceAccount(selectedSa!.id, selectedSa!.version, { active: false })
      : adminApi.restoreServiceAccount(selectedSa!.id, selectedSa!.version),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['admin-service-accounts'] }),
  });
  const purgeSaMutation = useMutation({
    mutationFn: () => adminApi.permanentDeleteServiceAccount(selectedSa!.id),
    onSuccess: () => {
      setPurgeSa(false); setSelectedId(null);
      void qc.invalidateQueries({ queryKey: ['admin-service-accounts'] });
    },
  });

  const toggleScope = (s: AgentScope) => {
    setScopes((prev) => (prev.includes(s) ? prev.filter((x) => x !== s) : [...prev, s]));
  };

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h1 className="text-[15px] font-semibold text-[#161615]">Agent 令牌</h1>
          {saQuery.data && (
            <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{accounts.length}</span>
          )}
        </div>
        <Button size="sm" onClick={() => setOpenCreateSa(true)}>
          <Plus className="w-3.5 h-3.5" />
          新建 Service Account
        </Button>
      </div>

      {saQuery.error && (
        <div className="px-6 pt-4">
          <ErrorAlert error={saQuery.error} />
        </div>
      )}

      {saQuery.isLoading ? (
        <LoadingBlock />
      ) : accounts.length === 0 ? (
        <EmptyState title="暂无 Service Account" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-4 lg:border-r border-[#E8E8E5] divide-y divide-[#E8E8E5] overflow-y-auto">
            {accounts.map((sa) => {
              const selected = selectedSa?.id === sa.id;
              return (
                <div
                  key={sa.id}
                  onClick={() => setSelectedId(sa.id)}
                  className={`px-5 py-3.5 cursor-pointer transition-colors ${
                    selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                  }`}
                >
                  <div className="flex items-center justify-between gap-2">
                    <div className="flex items-center gap-2 min-w-0">
                      <span
                        className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                          selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                        }`}
                      />
                      <span className="font-medium text-sm text-[#161615] truncate">{sa.name}</span>
                    </div>
                    <StatusBadge state={sa.active ? 'ready' : 'disabled'} />
                  </div>
                  <div className="mt-1.5 pl-3.5 flex items-center justify-between">
                    <code className="text-[11px] text-[#8A8A84]">{sa.id.slice(0, 8)}…</code>
                    <div onClick={(e) => e.stopPropagation()}>
                      <CopyButton text={sa.id} label="ID" />
                    </div>
                  </div>
                </div>
              );
            })}
          </div>

          <section className="lg:col-span-8 p-6 bg-white space-y-5 overflow-y-auto">
            {selectedSa && (
              <>
                <div className="flex items-center justify-between border-b border-[#E8E8E5] pb-3">
                  <div>
                    <h2 className="text-sm font-semibold text-[#161615]">Tokens：{selectedSa.name}</h2>
                    <div className="text-[11px] font-mono text-[#8A8A84] mt-0.5">
                      写权限需绑定显式 repository_ids，仅允许写入 refs/heads/agent/*
                    </div>
                  </div>
                  <div className="flex items-center gap-2">
                    <Button size="sm" onClick={() => setOpenCreateToken(true)} disabled={!selectedSa.active}>
                      <KeyRound className="w-3.5 h-3.5" />签发 Token
                    </Button>
                    <Button size="sm" variant="secondary" onClick={() => lifecycleMutation.mutate()}>
                      {selectedSa.active ? '软删除账号' : '恢复账号'}
                    </Button>
                    {!selectedSa.active && <Button size="sm" variant="danger" onClick={() => setPurgeSa(true)}>永久删除</Button>}
                  </div>
                </div>

                <ErrorAlert error={tokensQuery.error || rotateTokenMutation.error || deleteTokenMutation.error} />
                {tokensQuery.isLoading ? (
                  <LoadingBlock />
                ) : !tokensQuery.data || tokensQuery.data.items.length === 0 ? (
                  <EmptyState title="该服务账号暂无 Token" />
                ) : (
                  <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl">
                    {tokensQuery.data.items.map((t) => (
                      <div key={t.id} className="p-4 space-y-2.5">
                        <div className="flex items-center justify-between gap-2">
                          <div className="flex items-center gap-2.5">
                            <span className="font-medium text-sm text-[#161615]">{t.name}</span>
                            <StatusBadge state={t.revoked_at ? 'failed' : 'ready'} />
                          </div>
                          {!t.revoked_at && (
                            <div className="flex items-center gap-1.5">
                              <Button
                                size="sm"
                                variant="secondary"
                                onClick={() => rotateTokenMutation.mutate(t.id)}
                              >
                                <RefreshCw className="w-3 h-3" />
                                轮换
                              </Button>
                              <Button
                                size="sm"
                                variant="ghost"
                                onClick={() => setRevokeTarget({ id: t.id, name: t.name })}
                                title="撤销删除"
                              >
                                <Trash2 className="w-3.5 h-3.5 text-[#C81E1E]" />
                              </Button>
                            </div>
                          )}
                        </div>
                        <div className="flex flex-wrap gap-1">
                          {t.scopes.map((s) => (
                            <Badge key={s} tone="blue">
                              {s}
                            </Badge>
                          ))}
                        </div>
                        <div className="text-[11px] font-mono text-[#8A8A84] tabular-nums">
                          {t.expires_at ? `过期时间：${formatTime(t.expires_at)}` : '有效期：永久有效'}
                          {t.repository_ids.length > 0 && ` · 绑定仓库数：${t.repository_ids.length}`}
                        </div>
                      </div>
                    ))}
                  </div>
                )}
              </>
            )}
          </section>
        </div>
      )}

      <Modal open={openCreateSa} title="新建 Service Account" onClose={() => setOpenCreateSa(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createSaMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createSaMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">名称</label>
            <input
              required
              value={saName}
              onChange={(e) => setSaName(e.target.value)}
              placeholder="ci-agent-bot"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">描述</label>
            <textarea
              rows={2}
              value={saDesc}
              onChange={(e) => setSaDesc(e.target.value)}
              className="w-full p-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreateSa(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createSaMutation.isPending}>
              创建
            </Button>
          </div>
        </form>
      </Modal>

      <Modal open={openCreateToken} title="签发 Agent Token" onClose={() => setOpenCreateToken(false)} wide>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createTokenMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createTokenMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Token 名称</label>
            <input
              required
              value={tokenName}
              onChange={(e) => setTokenName(e.target.value)}
              placeholder="code-assistant-token"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-2">权限 Scopes</label>
            <div className="grid grid-cols-2 gap-2">
              {ALL_SCOPES.map((s) => (
                <label key={s} className="flex items-center gap-2 text-xs font-mono text-[#161615]">
                  <input type="checkbox" checked={scopes.includes(s)} onChange={() => toggleScope(s)} />
                  {s}
                </label>
              ))}
            </div>
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">
              显式绑定 Repository UUID（逗号分隔，写 Scope 必填）
            </label>
            <input
              value={repoIdsInput}
              onChange={(e) => setRepoIdsInput(e.target.value)}
              placeholder="uuid-1, uuid-2"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-xs font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="space-y-2">
            <div className="flex items-center justify-between">
              <label className="block text-xs font-medium text-[#52524E]">有效期（天）</label>
              <label className="inline-flex items-center gap-1.5 text-xs text-[#161615] cursor-pointer select-none">
                <input
                  type="checkbox"
                  checked={neverExpires}
                  onChange={(e) => setNeverExpires(e.target.checked)}
                />
                永久有效（永不过期）
              </label>
            </div>
            <input
              type="number"
              min={1}
              max={365}
              disabled={neverExpires}
              value={expiresDays}
              onChange={(e) => setExpiresDays(Number(e.target.value))}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE] disabled:bg-[#F7F7F6] disabled:text-[#8A8A84]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreateToken(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createTokenMutation.isPending}>
              签发 Token
            </Button>
          </div>
        </form>
      </Modal>

      <ConfirmDialog
        open={purgeSa}
        title={`永久删除 Service Account：${selectedSa?.name || ''}`}
        description="永久删除会撤销其令牌并删除账号记录，无法恢复。"
        confirmText={selectedSa?.name}
        confirmLabel="确认永久删除"
        isPending={purgeSaMutation.isPending}
        error={purgeSaMutation.error}
        onConfirm={() => purgeSaMutation.mutate()}
        onClose={() => setPurgeSa(false)}
      />

      <ConfirmDialog
        open={Boolean(revokeTarget)}
        title={`撤销 Agent Token：${revokeTarget?.name || ''}`}
        description="撤销后该令牌将立即失效，使用该令牌的自动化脚本或 Agent 将无法继续访问 Hub。"
        confirmLabel="确认撤销"
        isPending={deleteTokenMutation.isPending}
        error={deleteTokenMutation.error}
        onConfirm={() => {
          if (revokeTarget) deleteTokenMutation.mutate(revokeTarget.id);
        }}
        onClose={() => setRevokeTarget(null)}
      />

      <OneTimeSecretDialog
        open={Boolean(secretToken)}
        title="Agent Token 已生成"
        secret={secretToken || ''}
        onClose={() => setSecretToken(null)}
      />
    </div>
  );
}
