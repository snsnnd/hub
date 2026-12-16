import React, { useState } from 'react';
import { Link, useNavigate, useParams } from 'react-router-dom';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import {
  AlertTriangle,
  ArrowLeft,
  KeyRound,
  Rocket,
  RotateCcw,
  ShieldCheck,
  Terminal,
  Trash2,
} from 'lucide-react';
import { deploymentsApi, environmentsApi, sshApi } from '../../api/endpoints';
import type { Deployment, IssuedSshCertificate } from '../../api/types';
import { useProjectContext } from '../projects/ProjectLayout';
import {
  Badge,
  Button,
  ConfirmDialog,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  OneTimeSecretDialog,
  StatusBadge,
  formatTime,
} from '../../components/ui';

const ACTIVE_DEP = new Set(['queued', 'claimed', 'running']);

export function EnvironmentDetailPage() {
  const { projectId = '', envId = '' } = useParams();
  const { can } = useProjectContext();
  const qc = useQueryClient();
  const navigate = useNavigate();
  const [confirmDeleteEnv, setConfirmDeleteEnv] = useState(false);
  const [rollbackDepId, setRollbackDepId] = useState<string | null>(null);

  const [openDeploy, setOpenDeploy] = useState(false);
  const [releaseId, setReleaseId] = useState('');
  const [reconcileTarget, setReconcileTarget] = useState<Deployment | null>(null);
  const [observed, setObserved] = useState<'succeeded' | 'failed' | 'rolled_back'>('failed');

  const [openSshConfig, setOpenSshConfig] = useState(false);
  const [sshHost, setSshHost] = useState('');
  const [sshPort, setSshPort] = useState(22);
  const [sshUser, setSshUser] = useState('deploy');
  const [sshEnabled, setSshEnabled] = useState(true);

  const [openIssueCert, setOpenIssueCert] = useState(false);
  const [pubKey, setPubKey] = useState('');
  const [ttlSeconds, setTtlSeconds] = useState(600);
  const [issuedCert, setIssuedCert] = useState<IssuedSshCertificate | null>(null);

  const envQuery = useQuery({
    queryKey: ['env', envId],
    queryFn: () => environmentsApi.get(envId),
    enabled: Boolean(envId),
  });

  const depsQuery = useQuery({
    queryKey: ['env-deployments', envId],
    queryFn: () => deploymentsApi.list(envId),
    enabled: Boolean(envId),
    refetchInterval: (q) =>
      q.state.data?.items.some((d) => ACTIVE_DEP.has(d.state)) ? 3000 : false,
  });

  const sshConfigQuery = useQuery({
    queryKey: ['env-ssh-config', envId],
    queryFn: () => sshApi.getConfig(envId),
    enabled: Boolean(envId),
    retry: false,
  });

  const sshCertsQuery = useQuery({
    queryKey: ['env-ssh-certs', envId],
    queryFn: () => sshApi.listCertificates(envId),
    enabled: Boolean(envId),
  });

  const deployMutation = useMutation({
    mutationFn: () => deploymentsApi.create(envId, releaseId.trim()),
    onSuccess: () => {
      setOpenDeploy(false);
      setReleaseId('');
      setRollbackDepId(null);
      void qc.invalidateQueries({ queryKey: ['env', envId] });
      void qc.invalidateQueries({ queryKey: ['env-deployments', envId] });
    },
  });

  const deleteEnvMutation = useMutation({
    mutationFn: () => environmentsApi.delete(envId, envQuery.data!.version),
    onSuccess: () => {
      setConfirmDeleteEnv(false);
      void qc.invalidateQueries({ queryKey: ['project-envs', projectId] });
      navigate(`/projects/${projectId}/environments`);
    },
  });

  const cancelMutation = useMutation({
    mutationFn: (deployment: Deployment) => deploymentsApi.cancel(deployment.id, deployment.version),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['env-deployments', envId] }),
  });

  const rollbackMutation = useMutation({
    mutationFn: (deployment: Deployment) => deploymentsApi.rollback(deployment.id, deployment.version),
    onSuccess: () => {
      void qc.invalidateQueries({ queryKey: ['env', envId] });
      void qc.invalidateQueries({ queryKey: ['env-deployments', envId] });
    },
  });

  const reconcileMutation = useMutation({
    mutationFn: () =>
      deploymentsApi.reconcile(reconcileTarget!.id, reconcileTarget!.version, {
        observed,
        release_id: observed === 'succeeded' ? reconcileTarget!.release_id : undefined,
      }),
    onSuccess: () => {
      setReconcileTarget(null);
      void qc.invalidateQueries({ queryKey: ['env', envId] });
      void qc.invalidateQueries({ queryKey: ['env-deployments', envId] });
    },
  });

  const saveSshMutation = useMutation({
    mutationFn: () => {
      const existing = sshConfigQuery.data;
      const body = { host: sshHost.trim(), port: Number(sshPort), username: sshUser.trim(), enabled: sshEnabled };
      if (existing) {
        return sshApi.updateConfig(envId, existing.version, body);
      }
      return sshApi.createConfig(envId, body);
    },
    onSuccess: () => {
      setOpenSshConfig(false);
      void qc.invalidateQueries({ queryKey: ['env-ssh-config', envId] });
    },
  });

  const issueCertMutation = useMutation({
    mutationFn: () => sshApi.issueCertificate(envId, { public_key: pubKey.trim(), ttl_seconds: Number(ttlSeconds) }),
    onSuccess: (cert) => {
      setOpenIssueCert(false);
      setPubKey('');
      setIssuedCert(cert);
      void qc.invalidateQueries({ queryKey: ['env-ssh-certs', envId] });
    },
  });

  if (envQuery.isLoading) return <LoadingBlock />;
  if (envQuery.error || !envQuery.data) return <div className="p-6"><ErrorAlert error={envQuery.error} /></div>;

  const env = envQuery.data;
  const canManage = can('project.manage');
  const unknownDep = depsQuery.data?.items.find((d) => d.state === 'unknown');

  return (
    <div className="flex-1 flex flex-col min-h-0">
      {/* Compact Environment Sub-header */}
      <div className="px-6 py-3.5 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-3 bg-[#F7F7F6]/50">
        <div className="flex items-center gap-3">
          <Link
            to={`/projects/${projectId}/environments`}
            className="inline-flex items-center gap-1 text-xs text-[#52524E] hover:text-[#161615]"
          >
            <ArrowLeft className="w-3.5 h-3.5" />
            环境
          </Link>
          <span className="text-[#D4D4CF]">/</span>
          <h2 className="text-sm font-semibold text-[#161615]">{env.name}</h2>
          <span className="font-mono text-xs text-[#8A8A84]">{env.slug}</span>
          <StatusBadge state={env.state} />
        </div>

        {canManage && (
          <div className="flex items-center gap-2">
            <Button size="sm" disabled={env.state === 'unknown'} onClick={() => setOpenDeploy(true)}>
              <Rocket className="w-3.5 h-3.5" />
              发起部署
            </Button>
            <Button size="sm" variant="danger" onClick={() => setConfirmDeleteEnv(true)}>
              <Trash2 className="w-3.5 h-3.5" />
              删除环境
            </Button>
          </div>
        )}
      </div>

      {/* Unknown Freeze Strip — flush hairline alert */}
      {env.state === 'unknown' && (
        <div className="px-6 py-3 border-b border-[#FECDD3] bg-[#FFF1F2] text-[#9F1239] flex flex-wrap items-center justify-between gap-3">
          <div className="flex items-center gap-2.5 text-xs">
            <AlertTriangle className="w-4 h-4 text-[#BE123C] shrink-0" />
            <span>
              <strong className="font-semibold">环境已冻结（unknown）：</strong>
              Runner 租约过期，新部署已阻塞。请核对目标主机后执行显式对账以解冻。
            </span>
          </div>
          {canManage && unknownDep && (
            <Button size="sm" variant="danger" onClick={() => setReconcileTarget(unknownDep)}>
              <ShieldCheck className="w-3.5 h-3.5" />
              立即对账 (Reconcile)
            </Button>
          )}
        </div>
      )}

      {/* 2-Column Ops Workbench (replaces vertically stacked cards) */}
      <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
        {/* Left 7 cols: Deployment Timeline */}
        <section className="lg:col-span-7 border-r border-[#E8E8E5] flex flex-col min-h-0">
          <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between">
            <h3 className="text-xs font-semibold text-[#52524E]">部署时间线</h3>
            <span className="text-[11px] font-mono text-[#8A8A84] tabular-nums">
              {depsQuery.data?.items.length || 0} 条记录
            </span>
          </div>

          <div className="p-6 space-y-3 overflow-y-auto">
            <ErrorAlert error={depsQuery.error || cancelMutation.error || rollbackMutation.error} />
            {depsQuery.isLoading ? (
              <LoadingBlock />
            ) : !depsQuery.data || depsQuery.data.items.length === 0 ? (
              <EmptyState title="暂无部署记录" />
            ) : (
              <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl bg-white">
                {depsQuery.data.items.map((dep) => (
                  <div key={dep.id} className="p-4 space-y-2">
                    <div className="flex flex-wrap items-center justify-between gap-2">
                      <div className="flex items-center gap-2.5">
                        <StatusBadge state={dep.state} />
                        <Badge tone={dep.action === 'rollback' ? 'amber' : 'slate'}>{dep.action}</Badge>
                        <code className="text-xs font-mono text-[#161615] font-medium">{dep.release_id}</code>
                      </div>
                      <div className="flex items-center gap-1.5">
                        {canManage && ACTIVE_DEP.has(dep.state) && (
                          <Button size="sm" variant="danger" onClick={() => cancelMutation.mutate(dep)}>
                            取消
                          </Button>
                        )}
                        {canManage && dep.state === 'unknown' && (
                          <Button size="sm" variant="danger" onClick={() => setReconcileTarget(dep)}>
                            对账
                          </Button>
                        )}
                        {canManage && dep.state === 'succeeded' && env.previous_release_id && (
                          <Button
                            size="sm"
                            variant="secondary"
                            disabled={rollbackMutation.isPending}
                            onClick={() => setRollbackDepId(dep.id)}
                          >
                            <RotateCcw className="w-3 h-3" />
                            回滚
                          </Button>
                        )}
                      </div>
                    </div>

                    {dep.error_message && (
                      <div className="text-xs text-[#BE123C] font-mono bg-[#FFF1F2] px-2.5 py-1.5 rounded border border-[#FFE4E6]">
                        {dep.error_code}: {dep.error_message}
                      </div>
                    )}

                    <div className="text-[11px] font-mono text-[#8A8A84] flex flex-wrap gap-x-4 gap-y-1 tabular-nums">
                      <span>{dep.id}</span>
                      {dep.job_id && <span>job:{dep.job_id}</span>}
                      <span>创建 {formatTime(dep.created_at)}</span>
                      {dep.finished_at && <span>完成 {formatTime(dep.finished_at)}</span>}
                    </div>
                  </div>
                ))}
              </div>
            )}
          </div>
        </section>

        {/* Right 5 cols: Environment Spec + SSH Short-Lived Certificate Panel */}
        <aside className="lg:col-span-5 bg-[#F7F7F6]/40 divide-y divide-[#E8E8E5] overflow-y-auto">
          {/* Routing & Release Spec */}
          <div className="p-6 space-y-3">
            <h3 className="text-xs font-semibold text-[#52524E]">环境属性与版本指针</h3>
            <dl className="grid grid-cols-3 gap-y-2.5 text-xs">
              <dt className="text-[#8A8A84]">目标路由</dt>
              <dd className="col-span-2 flex flex-wrap gap-1.5 justify-end">
                {env.target_platform && <Badge tone="blue">{env.target_platform}</Badge>}
                {Object.entries(env.target_labels).map(([key, value]) => (
                  <Badge key={key}>{key}={value}</Badge>
                ))}
              </dd>
              <dt className="text-[#8A8A84]">当前 Release</dt>
              <dd className="col-span-2 font-mono text-right text-[#161615]">{env.current_release_id || '—'}</dd>
              <dt className="text-[#8A8A84]">上一 Release</dt>
              <dd className="col-span-2 font-mono text-right text-[#52524E]">{env.previous_release_id || '—'}</dd>
            </dl>
          </div>

          {/* SSH Config & Cert Issuance */}
          <div className="p-6 space-y-4">
            <div className="flex items-center justify-between gap-2">
              <div className="flex items-center gap-2">
                <Terminal className="w-3.5 h-3.5 text-[#52524E]" />
                <h3 className="text-xs font-semibold text-[#52524E]">SSH 短期证书 (Ed25519)</h3>
              </div>
              <div className="flex items-center gap-1.5">
                {canManage && (
                  <Button
                    size="sm"
                    variant="secondary"
                    onClick={() => {
                      if (sshConfigQuery.data) {
                        setSshHost(sshConfigQuery.data.host);
                        setSshPort(sshConfigQuery.data.port);
                        setSshUser(sshConfigQuery.data.username);
                        setSshEnabled(sshConfigQuery.data.enabled);
                      }
                      setOpenSshConfig(true);
                    }}
                  >
                    {sshConfigQuery.data ? '配置' : '启用 SSH'}
                  </Button>
                )}
                {sshConfigQuery.data?.enabled && (
                  <Button size="sm" onClick={() => setOpenIssueCert(true)}>
                    <KeyRound className="w-3 h-3" />
                    签发证书
                  </Button>
                )}
              </div>
            </div>

            {sshConfigQuery.data ? (
              <dl className="grid grid-cols-2 gap-y-2 text-xs bg-white border border-[#E8E8E5] rounded-xl p-3.5">
                <dt className="text-[#8A8A84]">状态</dt>
                <dd className="text-right">
                  <StatusBadge state={sshConfigQuery.data.enabled ? 'active' : 'disabled'} />
                </dd>
                <dt className="text-[#8A8A84]">目标主机</dt>
                <dd className="font-mono text-right text-[#161615]">
                  {sshConfigQuery.data.username}@{sshConfigQuery.data.host}:{sshConfigQuery.data.port}
                </dd>
                <dt className="text-[#8A8A84]">有效期约束</dt>
                <dd className="font-mono text-right text-[#52524E]">1–1800s · permit-pty</dd>
              </dl>
            ) : (
              <p className="text-xs text-[#8A8A84]">未配置 SSH 主机。</p>
            )}

            {sshCertsQuery.data && sshCertsQuery.data.items.length > 0 && (
              <div className="space-y-1.5">
                <div className="text-[11px] font-medium text-[#8A8A84]">最近签发记录（不存储正文）</div>
                <div className="divide-y divide-[#E8E8E5] border border-[#E8E8E5] rounded-xl bg-white text-xs font-mono">
                  {sshCertsQuery.data.items.map((c) => (
                    <div key={c.id} className="px-3 py-2 space-y-0.5">
                      <div className="flex items-center justify-between">
                        <span className="text-[#161615]">
                          #{c.serial} · {c.principal}
                        </span>
                        <span className="text-[11px] text-[#8A8A84] tabular-nums">
                          至 {formatTime(c.valid_before)}
                        </span>
                      </div>
                      <div className="text-[11px] text-[#8A8A84] truncate">{c.public_key_fingerprint}</div>
                    </div>
                  ))}
                </div>
              </div>
            )}
          </div>
        </aside>
      </div>

      {/* Modals */}
      <Modal open={openDeploy} title="发起环境部署" onClose={() => setOpenDeploy(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            deployMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={deployMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">目标 Release UUID</label>
            <input
              required
              value={releaseId}
              onChange={(e) => setReleaseId(e.target.value)}
              placeholder="从仓库 Release 页面复制 Release ID"
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono"
            />
          </div>
          <div className="flex justify-end gap-2">
            <Button type="button" variant="secondary" onClick={() => setOpenDeploy(false)}>
              取消
            </Button>
            <Button type="submit" disabled={deployMutation.isPending}>
              开始部署
            </Button>
          </div>
        </form>
      </Modal>

      <Modal
        open={Boolean(reconcileTarget)}
        title="显式对账解冻 (Reconcile)"
        onClose={() => setReconcileTarget(null)}
      >
        <form
          onSubmit={(e) => {
            e.preventDefault();
            reconcileMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={reconcileMutation.error} />
          <p className="text-xs text-[#52524E]">确认目标机器实际运行状态后提交观测结果，环境将解除冻结。</p>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">实际观测结果</label>
            <select
              value={observed}
              onChange={(e) => setObserved(e.target.value as 'succeeded' | 'failed' | 'rolled_back')}
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm"
            >
              <option value="failed">failed（部署未生效，保留旧版本）</option>
              <option value="succeeded">succeeded（新版本已生效）</option>
              <option value="rolled_back">rolled_back（已人工回滚）</option>
            </select>
          </div>
          <div className="flex justify-end gap-2">
            <Button type="button" variant="secondary" onClick={() => setReconcileTarget(null)}>
              取消
            </Button>
            <Button type="submit" variant="danger" disabled={reconcileMutation.isPending}>
              确认对账
            </Button>
          </div>
        </form>
      </Modal>

      <Modal open={openSshConfig} title="配置环境 SSH 主机" onClose={() => setOpenSshConfig(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            saveSshMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={saveSshMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">主机地址</label>
            <input
              required
              value={sshHost}
              onChange={(e) => setSshHost(e.target.value)}
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono"
            />
          </div>
          <div className="grid grid-cols-2 gap-3">
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">端口</label>
              <input
                type="number"
                min={1}
                max={65535}
                required
                value={sshPort}
                onChange={(e) => setSshPort(Number(e.target.value))}
                className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono"
              />
            </div>
            <div>
              <label className="block text-xs font-medium text-[#52524E] mb-1">SSH 用户名</label>
              <input
                required
                value={sshUser}
                onChange={(e) => setSshUser(e.target.value)}
                className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono"
              />
            </div>
          </div>
          <label className="flex items-center gap-2 text-xs">
            <input type="checkbox" checked={sshEnabled} onChange={(e) => setSshEnabled(e.target.checked)} />
            启用该环境的 SSH 短期证书签发
          </label>
          <div className="flex justify-end gap-2">
            <Button type="button" variant="secondary" onClick={() => setOpenSshConfig(false)}>
              取消
            </Button>
            <Button type="submit" disabled={saveSshMutation.isPending}>
              保存配置
            </Button>
          </div>
        </form>
      </Modal>

      <Modal open={openIssueCert} title="签发短期 Ed25519 SSH 证书" onClose={() => setOpenIssueCert(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            issueCertMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={issueCertMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">本地 ssh-ed25519 公钥</label>
            <textarea
              required
              rows={4}
              value={pubKey}
              onChange={(e) => setPubKey(e.target.value)}
              placeholder="ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAA..."
              className="w-full px-3 py-2 border border-[#D4D4CF] rounded-xl text-xs font-mono"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">有效期（1–1800 秒）</label>
            <input
              type="number"
              min={1}
              max={1800}
              value={ttlSeconds}
              onChange={(e) => setTtlSeconds(Number(e.target.value))}
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono"
            />
          </div>
          <div className="flex justify-end gap-2">
            <Button type="button" variant="secondary" onClick={() => setOpenIssueCert(false)}>
              取消
            </Button>
            <Button type="submit" disabled={issueCertMutation.isPending}>
              签发
            </Button>
          </div>
        </form>
      </Modal>

      {issuedCert && (
        <OneTimeSecretDialog
          open={Boolean(issuedCert)}
          title={`SSH 证书已签发（有效期 ${issuedCert.ttl_seconds}s）`}
          warning="服务端不存储证书正文，请立即下载为 id_ed25519-cert.pub 并执行下方连接命令。"
          secret={issuedCert.certificate}
          downloadFilename="id_ed25519-cert.pub"
          extraCommand={`ssh -i ~/.ssh/id_ed25519 -o CertificateFile=./id_ed25519-cert.pub -p ${issuedCert.port} ${issuedCert.username}@${issuedCert.host}`}
          onClose={() => setIssuedCert(null)}
        />
      )}

      <ConfirmDialog
        open={confirmDeleteEnv}
        title={`删除部署环境：${env.name}`}
        description={
          <>
            删除后该环境及其 SSH 配置将被移除；若当前存在未完成（queued/claimed/running）的部署任务，后端会拒绝删除。
          </>
        }
        confirmText={env.slug}
        confirmLabel="确认删除环境"
        isPending={deleteEnvMutation.isPending}
        error={deleteEnvMutation.error}
        onConfirm={() => deleteEnvMutation.mutate()}
        onClose={() => setConfirmDeleteEnv(false)}
      />

      <ConfirmDialog
        open={Boolean(rollbackDepId)}
        title="确认回滚部署"
        description="将触发一次新的回滚部署任务，把当前环境恢复到上一发布版本（Previous Release）。"
        confirmLabel="确认回滚"
        danger={false}
        isPending={rollbackMutation.isPending}
        error={rollbackMutation.error}
        onConfirm={() => {
          const deployment = depsQuery.data?.items.find((d) => d.id === rollbackDepId);
          if (deployment) rollbackMutation.mutate(deployment);
        }}
        onClose={() => setRollbackDepId(null)}
      />
    </div>
  );
}
