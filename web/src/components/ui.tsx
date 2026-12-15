import React, { useState } from 'react';
import { AlertCircle, Check, Copy, Download, Loader2, ShieldAlert, X } from 'lucide-react';
import { HubApiError } from '../api/client';

export function Button({
  variant = 'primary',
  size = 'md',
  className = '',
  ...props
}: React.ButtonHTMLAttributes<HTMLButtonElement> & {
  variant?: 'primary' | 'secondary' | 'danger' | 'ghost';
  size?: 'sm' | 'md';
}) {
  const base =
    'inline-flex items-center justify-center gap-1.5 rounded-xl font-medium whitespace-nowrap shrink-0 transition-all duration-150 focus:outline-none focus-visible:ring-2 focus-visible:ring-[#0B63CE] focus-visible:ring-offset-1 disabled:opacity-45 disabled:cursor-not-allowed';
  const sizes = size === 'sm' ? 'h-7 px-3 text-xs' : 'h-8 px-3.5 text-[13px]';
  const variants = {
    primary: 'bg-[#18181B] text-white hover:bg-[#2E2E32]',
    secondary: 'bg-white text-[#161615] border border-[#D4D4CF] hover:bg-[#F7F7F6]',
    danger: 'bg-[#BE123C] text-white hover:bg-[#9F1239]',
    ghost: 'text-[#52524E] hover:bg-[#EFEFEC] hover:text-[#161615]',
  };
  return <button className={`${base} ${sizes} ${variants[variant]} ${className}`} {...props} />;
}

export function Badge({
  children,
  tone = 'slate',
}: {
  children: React.ReactNode;
  tone?: 'slate' | 'green' | 'amber' | 'red' | 'blue' | 'indigo';
}) {
  const tones = {
    slate: 'bg-[#F3F3F1] text-[#52524E] border-[#E4E4E0]',
    green: 'bg-[#F0FDF4] text-[#15803D] border-[#DCFCE7]',
    amber: 'bg-[#FFFBEB] text-[#B45309] border-[#FEF3C7]',
    red: 'bg-[#FFF1F2] text-[#BE123C] border-[#FFE4E6]',
    blue: 'bg-[#EFF6FF] text-[#0B63CE] border-[#DBEAFE]',
    indigo: 'bg-[#F3F3F1] text-[#161615] border-[#D4D4CF]',
  };
  return (
    <span
      className={`inline-flex items-center px-2 py-0.5 rounded-full text-[11px] font-mono leading-none border ${tones[tone]}`}
    >
      {children}
    </span>
  );
}

/** Signature detail: crisp 6px status dot + restrained mono label instead of pastel pill noise */
export function StatusBadge({ state }: { state: string }) {
  const map: Record<string, { label: string; dot: string; text: string }> = {
    ready: { label: 'ready', dot: 'bg-[#15803D]', text: 'text-[#161615]' },
    active: { label: 'active', dot: 'bg-[#15803D]', text: 'text-[#161615]' },
    succeeded: { label: 'succeeded', dot: 'bg-[#15803D]', text: 'text-[#15803D]' },
    published: { label: 'published', dot: 'bg-[#15803D]', text: 'text-[#15803D]' },
    success: { label: 'success', dot: 'bg-[#15803D]', text: 'text-[#15803D]' },
    running: { label: 'running', dot: 'bg-[#0B63CE]', text: 'text-[#0B63CE]' },
    claimed: { label: 'claimed', dot: 'bg-[#0B63CE]', text: 'text-[#0B63CE]' },
    queued: { label: 'queued', dot: 'bg-[#6366F1]', text: 'text-[#52524E]' },
    draining: { label: 'draining', dot: 'bg-[#B45309]', text: 'text-[#B45309]' },
    archived: { label: 'archived', dot: 'bg-[#B45309]', text: 'text-[#B45309]' },
    reconciling: { label: 'reconciling', dot: 'bg-[#B45309]', text: 'text-[#B45309]' },
    unknown: { label: 'unknown · 已冻结', dot: 'bg-[#BE123C]', text: 'text-[#BE123C] font-medium' },
    blocked: { label: 'blocked', dot: 'bg-[#BE123C]', text: 'text-[#BE123C]' },
    failed: { label: 'failed', dot: 'bg-[#BE123C]', text: 'text-[#BE123C]' },
    failure: { label: 'failure', dot: 'bg-[#BE123C]', text: 'text-[#BE123C]' },
    denied: { label: 'denied', dot: 'bg-[#BE123C]', text: 'text-[#BE123C]' },
    canceled: { label: 'canceled', dot: 'bg-[#8A8A84]', text: 'text-[#8A8A84]' },
    cancelled: { label: 'canceled', dot: 'bg-[#8A8A84]', text: 'text-[#8A8A84]' },
    disabled: { label: 'disabled', dot: 'bg-[#8A8A84]', text: 'text-[#8A8A84]' },
    revoked: { label: 'revoked', dot: 'bg-[#8A8A84]', text: 'text-[#8A8A84]' },
  };
  const item = map[state] || { label: state, dot: 'bg-[#8A8A84]', text: 'text-[#52524E]' };
  return (
    <span className={`inline-flex items-center gap-1.5 text-xs font-mono ${item.text}`}>
      <span className={`w-1.5 h-1.5 rounded-full shrink-0 ${item.dot}`} />
      <span>{item.label}</span>
    </span>
  );
}

/** Flat hairline surface container — no drop shadows or card-in-card nesting */
export function Card({
  children,
  className = '',
}: {
  children: React.ReactNode;
  className?: string;
}) {
  return <div className={`bg-white border border-[#E5E5E1] rounded-2xl ${className}`}>{children}</div>;
}

export function ErrorAlert({ error }: { error: unknown }) {
  if (!error) return null;
  const err = error instanceof HubApiError ? error : null;
  const msg = err ? err.message : error instanceof Error ? error.message : String(error);
  return (
    <div className="flex items-start gap-2.5 px-4 py-3 rounded-xl bg-[#FFF1F2] border border-[#FECDD3] text-[#9F1239] text-[13px]">
      <AlertCircle className="w-4 h-4 mt-0.5 shrink-0 text-[#BE123C]" />
      <div className="min-w-0 flex-1">
        <div className="font-medium">{err ? `${err.code}：${msg}` : msg}</div>
        {err?.requestId && (
          <div className="text-[11px] text-[#BE123C]/80 font-mono mt-0.5">Request ID: {err.requestId}</div>
        )}
      </div>
    </div>
  );
}

export function LoadingBlock({ text = '正在加载数据' }: { text?: string }) {
  return (
    <div className="flex items-center gap-2 py-8 px-4 text-[#8A8A84] text-xs font-mono">
      <Loader2 className="w-3.5 h-3.5 animate-spin" />
      <span>{text}</span>
    </div>
  );
}

export function EmptyState({
  title,
  description,
  action,
}: {
  title: string;
  description?: string;
  action?: React.ReactNode;
}) {
  return (
    <div className="py-10 px-6 border border-dashed border-[#D4D4CF] rounded-2xl bg-[#F7F7F6]/60 text-left">
      <p className="text-sm font-medium text-[#161615]">{title}</p>
      {description && <p className="text-xs text-[#52524E] mt-1">{description}</p>}
      {action && <div className="mt-3.5">{action}</div>}
    </div>
  );
}

export function Modal({
  open,
  title,
  onClose,
  children,
  wide = false,
}: {
  open: boolean;
  title: string;
  onClose: () => void;
  children: React.ReactNode;
  wide?: boolean;
}) {
  if (!open) return null;
  return (
    <div className="fixed inset-0 z-50 flex items-center justify-center bg-black/30 backdrop-blur-[2px] p-4">
      <div
        className={`bg-white rounded-2xl shadow-2xl border border-[#E5E5E1] overflow-hidden w-full ${
          wide ? 'max-w-2xl' : 'max-w-lg'
        } max-h-[90vh] flex flex-col`}
      >
        <div className="flex items-center justify-between px-5 py-3 border-b border-[#E8E8E5]">
          <h3 className="text-sm font-semibold text-[#161615]">{title}</h3>
          <button
            onClick={onClose}
            className="p-1.5 rounded-lg text-[#8A8A84] hover:text-[#161615] hover:bg-[#F3F3F1]"
          >
            <X className="w-4 h-4" />
          </button>
        </div>
        <div className="p-5 overflow-y-auto">{children}</div>
      </div>
    </div>
  );
}

export function CopyButton({ text, label = '复制' }: { text: string; label?: string }) {
  const [copied, setCopied] = useState(false);
  return (
    <Button
      type="button"
      variant="secondary"
      size="sm"
      onClick={() => {
        void navigator.clipboard.writeText(text);
        setCopied(true);
        setTimeout(() => setCopied(false), 1800);
      }}
    >
      {copied ? <Check className="w-3 h-3 text-[#15803D]" /> : <Copy className="w-3 h-3" />}
      {copied ? '已复制' : label}
    </Button>
  );
}

export function OneTimeSecretDialog({
  open,
  title,
  warning = '该凭据仅在此处显示一次，关闭后服务端不会再次返回明文。请立即保存。',
  secret,
  downloadFilename,
  extraCommand,
  onClose,
}: {
  open: boolean;
  title: string;
  warning?: string;
  secret: string;
  downloadFilename?: string;
  extraCommand?: string;
  onClose: () => void;
}) {
  const handleDownload = () => {
    if (!downloadFilename) return;
    const blob = new Blob([secret], { type: 'text/plain;charset=utf-8' });
    const url = URL.createObjectURL(blob);
    const a = document.createElement('a');
    a.href = url;
    a.download = downloadFilename;
    a.click();
    URL.revokeObjectURL(url);
  };

  return (
    <Modal open={open} title={title} onClose={onClose} wide>
      <div className="space-y-4">
        <div className="flex items-start gap-2.5 p-3.5 rounded-xl bg-[#FFFBEB] border border-[#FDE68A] text-[#92400E] text-xs">
          <ShieldAlert className="w-4 h-4 mt-0.5 shrink-0 text-[#B45309]" />
          <span>{warning}</span>
        </div>

        <div>
          <div className="flex items-center justify-between mb-1.5">
            <span className="text-xs font-medium text-[#52524E]">凭据明文</span>
            <div className="flex items-center gap-2">
              <CopyButton text={secret} />
              {downloadFilename && (
                <Button type="button" variant="secondary" size="sm" onClick={handleDownload}>
                  <Download className="w-3 h-3" />
                  下载 {downloadFilename}
                </Button>
              )}
            </div>
          </div>
          <pre className="p-3.5 rounded-xl bg-[#18181B] text-[#E4E4E7] font-mono text-xs overflow-x-auto whitespace-pre-wrap break-all">
            {secret}
          </pre>
        </div>

        {extraCommand && (
          <div>
            <div className="flex items-center justify-between mb-1.5">
              <span className="text-xs font-medium text-[#52524E]">连接命令</span>
              <CopyButton text={extraCommand} label="复制命令" />
            </div>
            <pre className="p-3 rounded-md bg-[#F7F7F6] border border-[#E8E8E5] text-[#161615] font-mono text-xs overflow-x-auto whitespace-pre-wrap break-all">
              {extraCommand}
            </pre>
          </div>
        )}

        <div className="flex justify-end pt-2">
          <Button onClick={onClose}>我已保存，关闭</Button>
        </div>
      </div>
    </Modal>
  );
}

export function formatBytes(bytes: number): string {
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 * 1024) return `${(bytes / 1024).toFixed(1)} KiB`;
  return `${(bytes / (1024 * 1024)).toFixed(2)} MiB`;
}

export function formatTime(iso?: string | null): string {
  if (!iso) return '—';
  const d = new Date(iso);
  if (Number.isNaN(d.getTime())) return iso;
  const pad = (n: number) => String(n).padStart(2, '0');
  return `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}:${pad(
    d.getMinutes()
  )}`;
}
