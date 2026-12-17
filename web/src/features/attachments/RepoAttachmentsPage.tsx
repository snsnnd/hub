import React, { useMemo, useRef, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { Download, Pause, Trash2, Upload } from 'lucide-react';
import { attachmentsApi, type ResumableUploadProgress } from '../../api/endpoints';
import { downloadAuthorizedFile } from '../../api/client';
import { useRepoContext } from '../repositories/RepoLayout';
import {
  Button,
  ConfirmDialog,
  CopyButton,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  formatBytes,
  formatTime,
} from '../../components/ui';

const MAX_CHUNKED_BYTES = 512 * 1024 * 1024; // 512 MiB (4 MiB per chunk)

export function RepoAttachmentsPage() {
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();
  const fileRef = useRef<HTMLInputElement>(null);
  const abortRef = useRef<AbortController | null>(null);

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [uploadError, setUploadError] = useState<unknown>(null);
  const [uploadState, setUploadState] = useState<ResumableUploadProgress | null>(null);
  const [showTrash, setShowTrash] = useState(false);
  const [deleteTarget, setDeleteTarget] = useState<{ id: string; version: number; name: string; deleted?: boolean } | null>(null);

  const { data, isLoading, error } = useQuery({
    queryKey: ['repo-attachments', repo.id, showTrash],
    queryFn: () => attachmentsApi.list(repo.id, undefined, showTrash),
  });

  const items = data?.items ?? [];
  const activeAtt = useMemo(
    () => items.find((a) => a.id === selectedId) ?? items[0] ?? null,
    [items, selectedId]
  );

  const deleteMutation = useMutation({
    mutationFn: ({ id, version }: { id: string; version: number }) => attachmentsApi.delete(id, version),
    onSuccess: () => {
      setDeleteTarget(null);
      void qc.invalidateQueries({ queryKey: ['repo-attachments', repo.id] });
    },
  });

  const restoreMutation = useMutation({
    mutationFn: ({ id, version }: { id: string; version: number }) => attachmentsApi.restore(id, version),
    onSuccess: () => void qc.invalidateQueries({ queryKey: ['repo-attachments', repo.id] }),
  });
  const purgeMutation = useMutation({
    mutationFn: (id: string) => attachmentsApi.permanentDelete(id),
    onSuccess: () => {
      setDeleteTarget(null);
      void qc.invalidateQueries({ queryKey: ['repo-attachments', repo.id] });
    },
  });

  const handleFileChange = async (e: React.ChangeEvent<HTMLInputElement>) => {
    const file = e.target.files?.[0];
    e.target.value = '';
    if (!file) return;
    setUploadError(null);
    if (file.size > MAX_CHUNKED_BYTES) {
      setUploadError(new Error(`文件超过 512 MiB 分片上限（当前 ${formatBytes(file.size)}）`));
      return;
    }
    const controller = new AbortController();
    abortRef.current = controller;
    try {
      setUploadState({
        pct: 0,
        uploadedBytes: 0,
        totalBytes: file.size,
        chunkIndex: 0,
        totalChunks: Math.max(1, Math.ceil(file.size / (4 * 1024 * 1024))),
        phase: 'uploading',
        resumed: false,
      });
      const created = await attachmentsApi.uploadResumable(
        repo.id,
        file,
        file.name,
        (progress) => setUploadState(progress),
        controller.signal
      );
      setSelectedId(created.id);
      void qc.invalidateQueries({ queryKey: ['repo-attachments', repo.id] });
    } catch (err) {
      setUploadError(err);
    } finally {
      abortRef.current = null;
      setUploadState(null);
    }
  };

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5 flex-wrap">
          <h2 className="text-sm font-semibold text-[#161615]">仓库附件</h2>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{items.length}</span>}
          <span className="text-[11px] font-mono text-[#8A8A84]">
            分片断点续传上限 512 MiB（每片 4 MiB）· 软删除保留 7 天
          </span>
        </div>
        <div className="flex items-center gap-2">
          <label className="inline-flex items-center gap-1.5 text-xs text-[#52524E]"><input type="checkbox" checked={showTrash} onChange={(e) => setShowTrash(e.target.checked)} />附件回收站</label>
        {can('repository.write') && repo.state === 'ready' && !showTrash && (
          <div>
            <input ref={fileRef} type="file" className="hidden" onChange={handleFileChange} />
            <Button size="sm" disabled={Boolean(uploadState)} onClick={() => fileRef.current?.click()}>
              <Upload className="w-3.5 h-3.5" />
              上传附件
            </Button>
          </div>
        )}
        </div>
      </div>

      {uploadState && (
        <div className="px-6 py-3 border-b border-[#E8E8E5] bg-[#F7F7F6] space-y-1.5">
          <div className="flex items-center justify-between gap-3 text-xs text-[#52524E]">
            <span>
              {uploadState.phase === 'processing'
                ? '服务端流式校验 SHA-256 并原子发布...'
                : `${uploadState.resumed ? '断点续传中' : '分片上传中'} · 分片 ${uploadState.chunkIndex}/${uploadState.totalChunks}（${formatBytes(uploadState.uploadedBytes)} / ${formatBytes(uploadState.totalBytes)}）`}
            </span>
            <div className="flex items-center gap-2">
              <span className="font-mono tabular-nums">{uploadState.pct}%</span>
              {uploadState.phase === 'uploading' && (
                <Button
                  size="sm"
                  variant="secondary"
                  onClick={() => abortRef.current?.abort()}
                >
                  <Pause className="w-3 h-3" />
                  暂停
                </Button>
              )}
            </div>
          </div>
          <div className="w-full h-1.5 bg-[#E8E8E5] rounded-full overflow-hidden">
            <div className="h-full bg-[#18181B] transition-all" style={{ width: `${uploadState.pct}%` }} />
          </div>
        </div>
      )}

      {(error || uploadError || deleteMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error || uploadError || deleteMutation.error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : items.length === 0 ? (
        <EmptyState title="暂无附件" description="支持 4 MiB 分片断点续传，单文件最大 512 MiB。" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-8 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">文件名</th>
                  <th className="py-2 px-3 font-medium">大小</th>
                  <th className="py-2 px-3 font-medium">SHA-256</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">上传时间</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {items.map((att) => {
                  const selected = activeAtt?.id === att.id;
                  return (
                    <tr
                      key={att.id}
                      onClick={() => setSelectedId(att.id)}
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
                          <span className="font-medium text-[#161615] truncate">{att.display_name}</span>
                        </div>
                      </td>
                      <td className="py-2.5 px-3 text-xs font-mono text-[#52524E] tabular-nums">
                        {formatBytes(att.size)}
                      </td>
                      <td className="py-2.5 px-3 font-mono text-xs text-[#8A8A84]">{att.sha256.slice(0, 12)}…</td>
                      <td className="py-2.5 pl-3 pr-6 text-right text-xs font-mono text-[#8A8A84] tabular-nums whitespace-nowrap">
                        {formatTime(att.created_at)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeAtt && (
              <>
                <div className="space-y-4">
                  <div>
                    <div className="text-[11px] font-mono text-[#8A8A84]">{activeAtt.content_type}</div>
                    <h3 className="text-sm font-semibold text-[#161615] mt-1 break-all">
                      {activeAtt.display_name}
                    </h3>
                  </div>

                  <div className="border-t border-[#E8E8E5] pt-4 space-y-2 text-[11px] font-mono text-[#52524E]">
                    <div className="flex justify-between gap-2">
                      <span className="text-[#8A8A84]">大小</span>
                      <span className="tabular-nums">{formatBytes(activeAtt.size)}</span>
                    </div>
                    <div className="flex justify-between gap-2">
                      <span className="text-[#8A8A84]">上传时间</span>
                      <span className="tabular-nums">{formatTime(activeAtt.created_at)}</span>
                    </div>
                    <div className="pt-1 space-y-1">
                      <div className="text-[#8A8A84]">SHA-256</div>
                      <div className="flex items-center justify-between gap-2 px-2.5 py-1.5 bg-white border border-[#E8E8E5] rounded-xl">
                        <code className="truncate text-[#161615]">{activeAtt.sha256}</code>
                        <CopyButton text={activeAtt.sha256} label="复制" />
                      </div>
                    </div>
                  </div>
                </div>

                <div className="border-t border-[#E8E8E5] pt-4 flex items-center justify-between gap-2">
                  <Button
                    size="sm"
                    onClick={() => void downloadAuthorizedFile(activeAtt.download_url, activeAtt.display_name)}
                  >
                    <Download className="w-3.5 h-3.5" />
                    下载文件
                  </Button>
                  {can('project.manage') && (showTrash ? (
                    <div className="flex gap-2">
                      <Button size="sm" variant="secondary" onClick={() => restoreMutation.mutate({ id: activeAtt.id, version: activeAtt.version })}>恢复</Button>
                      <Button size="sm" variant="danger" onClick={() => setDeleteTarget({ id: activeAtt.id, version: activeAtt.version, name: activeAtt.display_name, deleted: true })}>永久删除</Button>
                    </div>
                  ) : (
                    <Button
                      size="sm"
                      variant="danger"
                      disabled={deleteMutation.isPending}
                      onClick={() => setDeleteTarget({ id: activeAtt.id, version: activeAtt.version, name: activeAtt.display_name })}
                    >
                      <Trash2 className="w-3.5 h-3.5" />
                      软删除
                    </Button>
                  ))}
                </div>
              </>
            )}
          </aside>
        </div>
      )}

      <ConfirmDialog
        open={Boolean(deleteTarget)}
        title={`${deleteTarget?.deleted ? '永久删除' : '软删除'}附件：${deleteTarget?.name || ''}`}
        description={deleteTarget?.deleted ? '永久删除后对象和记录都无法恢复。' : '附件将被软删除并移入回收站。'}
        confirmLabel={deleteTarget?.deleted ? '确认永久删除' : '确认软删除'}
        isPending={deleteMutation.isPending || purgeMutation.isPending}
        error={deleteMutation.error || purgeMutation.error}
        onConfirm={() => {
          if (deleteTarget) deleteTarget.deleted ? purgeMutation.mutate(deleteTarget.id) : deleteMutation.mutate({ id: deleteTarget.id, version: deleteTarget.version });
        }}
        onClose={() => setDeleteTarget(null)}
      />
    </div>
  );
}
