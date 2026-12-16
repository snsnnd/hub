import React, { useEffect, useMemo, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import {
  ChevronRight,
  Edit3,
  FileCode2,
  Folder,
  GitBranch,
  PanelLeftClose,
  PanelLeftOpen,
  Plus,
  Send,
  Trash2,
} from 'lucide-react';
import { reposApi } from '../../api/endpoints';
import type { CommitChange, TreeEntry } from '../../api/types';
import { useRepoContext } from './RepoLayout';
import {
  Badge,
  Button,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  formatBytes,
} from '../../components/ui';

function decodeBase64Utf8(b64: string): string {
  try {
    const bin = atob(b64);
    const bytes = new Uint8Array(bin.length);
    for (let i = 0; i < bin.length; i++) bytes[i] = bin.charCodeAt(i);
    return new TextDecoder('utf-8', { fatal: false }).decode(bytes);
  } catch {
    return '(二进制文件，无法按 UTF-8 文本预览)';
  }
}

export function RepoCodePage() {
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();

  const [selectedRef, setSelectedRef] = useState<string>(`refs/heads/${repo.default_branch}`);
  const [currentPath, setCurrentPath] = useState<string>('');
  const [selectedBlob, setSelectedBlob] = useState<TreeEntry | null>(null);
  const [treeCollapsed, setTreeCollapsed] = useState(false);

  const [staged, setStaged] = useState<CommitChange[]>([]);
  const [stagedContext, setStagedContext] = useState<{ branch: string; baseOid: string | null } | null>(null);
  const [editingText, setEditingText] = useState<string | null>(null);
  const [openNewFile, setOpenNewFile] = useState(false);
  const [newFilePath, setNewFilePath] = useState('');
  const [newFileContent, setNewFileContent] = useState('');
  const [openCommitModal, setOpenCommitModal] = useState(false);
  const [commitMessage, setCommitMessage] = useState('');

  const refsQuery = useQuery({
    queryKey: ['repo-refs', repo.id],
    queryFn: () => reposApi.listRefs(repo.id),
  });

  const allRefs = useMemo(() => refsQuery.data?.items || [], [refsQuery.data]);
  const branches = useMemo(() => allRefs.filter((r) => r.type === 'branch'), [allRefs]);
  const refExists = useMemo(() => allRefs.some((r) => r.name === selectedRef), [allRefs, selectedRef]);

  useEffect(() => {
    if (refsQuery.isSuccess && allRefs.length > 0 && !refExists) {
      const fallback = branches[0]?.name || allRefs[0].name;
      setSelectedRef(fallback);
      setCurrentPath('');
      setSelectedBlob(null);
    }
  }, [refsQuery.isSuccess, allRefs, branches, refExists]);

  const activeBranchObj = useMemo(
    () => branches.find((b) => b.name === selectedRef),
    [branches, selectedRef]
  );

  const treeQuery = useQuery({
    queryKey: ['repo-tree', repo.id, selectedRef, currentPath],
    queryFn: () => reposApi.tree(repo.id, selectedRef, currentPath || undefined),
    enabled: refsQuery.isSuccess && refExists,
  });

  const blobQuery = useQuery({
    queryKey: ['repo-blob', repo.id, selectedBlob?.oid],
    queryFn: () => reposApi.blob(repo.id, selectedBlob!.oid),
    enabled: Boolean(selectedBlob?.oid),
  });

  const commitMutation = useMutation({
    mutationFn: () =>
      reposApi.commitChanges(repo.id, {
        branch: stagedContext?.branch ?? selectedRef,
        expected_head_oid: stagedContext?.baseOid ?? null,
        message: commitMessage.trim(),
        changes: staged,
      }),
    onSuccess: () => {
      setStaged([]);
      setStagedContext(null);
      setCommitMessage('');
      setOpenCommitModal(false);
      setEditingText(null);
      void qc.invalidateQueries({ queryKey: ['repo-refs', repo.id] });
      void qc.invalidateQueries({ queryKey: ['repo-tree', repo.id] });
      void qc.invalidateQueries({ queryKey: ['repo-commits', repo.id] });
    },
  });

  const decodedBlob = useMemo(() => {
    if (!blobQuery.data) return '';
    return blobQuery.data.encoding === 'base64'
      ? decodeBase64Utf8(blobQuery.data.content)
      : blobQuery.data.content;
  }, [blobQuery.data]);

  const codeLines = useMemo(() => decodedBlob.split('\n'), [decodedBlob]);

  const stageChange = (change: CommitChange) => {
    if (!stagedContext) {
      setStagedContext({ branch: selectedRef, baseOid: activeBranchObj?.oid ?? null });
    }
    setStaged((prev) => {
      const idx = prev.findIndex((c) => c.path === change.path);
      if (idx >= 0) {
        const next = [...prev];
        next[idx] = change;
        return next;
      }
      return [...prev, change];
    });
  };

  const breadcrumbs = currentPath ? currentPath.split('/') : [];
  const canWrite = can('repository.write') && repo.state === 'ready' && selectedRef.startsWith('refs/heads/');

  return (
    <div className="flex-1 flex flex-col min-h-0">
      {/* Compact IDE Toolbar (44px) */}
      <div className="px-6 h-11 border-b border-[#E8E8E5] bg-[#F7F7F6]/60 flex items-center justify-between gap-3">
        <div className="flex items-center gap-3 min-w-0">
          <div className="flex items-center gap-1.5">
            <GitBranch className="w-3.5 h-3.5 text-[#52524E]" />
            <select
              value={selectedRef}
              onChange={(e) => {
                const nextRef = e.target.value;
                if (staged.length > 0 &&
                    !window.confirm('切换引用会丢弃尚未提交的暂存变更，是否继续？')) {
                  return;
                }
                setStaged([]);
                setStagedContext(null);
                setSelectedRef(nextRef);
                setCurrentPath('');
                setSelectedBlob(null);
                setEditingText(null);
              }}
              className="h-7 px-2 bg-white border border-[#D4D4CF] rounded-xl text-xs font-mono text-[#161615] focus:outline-none focus:border-[#0B63CE]"
            >
              {refsQuery.data?.items.length ? (
                refsQuery.data.items.map((r) => (
                  <option key={r.name} value={r.name}>
                    {r.name.replace(/^refs\/(heads|tags)\//, '')} ({r.type})
                  </option>
                ))
              ) : (
                <option value={`refs/heads/${repo.default_branch}`}>{repo.default_branch}</option>
              )}
            </select>
          </div>

          <div className="flex items-center gap-1 text-xs font-mono text-[#52524E] truncate">
            <button
              onClick={() => {
                setCurrentPath('');
                setSelectedBlob(null);
                setEditingText(null);
              }}
              className="hover:text-[#0B63CE] font-medium"
            >
              /
            </button>
            {breadcrumbs.map((seg, i) => {
              const p = breadcrumbs.slice(0, i + 1).join('/');
              return (
                <React.Fragment key={p}>
                  <ChevronRight className="w-3 h-3 text-[#8A8A84]" />
                  <button
                    onClick={() => {
                      setCurrentPath(p);
                      setSelectedBlob(null);
                      setEditingText(null);
                    }}
                    className="hover:text-[#0B63CE]"
                  >
                    {seg}
                  </button>
                </React.Fragment>
              );
            })}
          </div>
        </div>

        <div className="flex items-center gap-2 shrink-0">
          {treeQuery.data && (
            <span className="text-[11px] font-mono text-[#8A8A84] hidden md:inline">
              HEAD {treeQuery.data.oid.slice(0, 7)}
            </span>
          )}
          {canWrite && (
            <Button size="sm" variant="secondary" onClick={() => setOpenNewFile(true)}>
              <Plus className="w-3.5 h-3.5" />
              新建文件
            </Button>
          )}
          {canWrite && staged.length > 0 && (
            <Button size="sm" onClick={() => setOpenCommitModal(true)}>
              <Send className="w-3 h-3" />
              提交变更 ({staged.length})
            </Button>
          )}
        </div>
      </div>

      {/* Full-bleed IDE Split Pane (no floating cards) */}
      {refsQuery.data && refsQuery.data.items.length === 0 ? (
        <div className="p-6">
          <EmptyState
            title="空仓库"
            description="使用 Git push 推送初始提交，或点击右上角「新建文件」直接创建首笔提交。"
          />
        </div>
      ) : (
        <div className="flex-1 flex min-h-0">
          {/* Left File Explorer (260px, collapsible) */}
          {!treeCollapsed && (
          <aside className="w-[260px] shrink-0 border-r border-[#E8E8E5] bg-[#F7F7F6]/40 overflow-y-auto">
            {treeQuery.isLoading ? (
              <LoadingBlock />
            ) : treeQuery.error ? (
              <div className="p-3">
                <ErrorAlert error={treeQuery.error} />
              </div>
            ) : (
              <div className="py-1.5">
                {currentPath && (
                  <button
                    onClick={() => {
                      const parts = currentPath.split('/');
                      parts.pop();
                      setCurrentPath(parts.join('/'));
                      setSelectedBlob(null);
                    }}
                    className="w-full h-8 px-4 text-left text-xs font-mono text-[#0B63CE] hover:bg-[#EFEFEC]"
                  >
                    ..
                  </button>
                )}
                {(treeQuery.data?.items || []).map((entry) => {
                  const active = selectedBlob?.path === entry.path;
                  return (
                    <button
                      key={entry.path}
                      onClick={() => {
                        if (entry.type === 'tree') {
                          setCurrentPath(entry.path);
                          setSelectedBlob(null);
                          setEditingText(null);
                        } else {
                          setSelectedBlob(entry);
                          setEditingText(null);
                        }
                      }}
                      className={`w-full h-8 px-4 text-left flex items-center justify-between gap-2 transition-colors ${
                        active
                          ? 'bg-[#EAEAE6] text-[#161615] font-medium'
                          : 'text-[#52524E] hover:bg-[#EFEFEC] hover:text-[#161615]'
                      }`}
                    >
                      <span className="flex items-center gap-2 min-w-0">
                        {entry.type === 'tree' ? (
                          <Folder className="w-3.5 h-3.5 text-[#8A8A84] shrink-0" />
                        ) : (
                          <FileCode2 className="w-3.5 h-3.5 text-[#8A8A84] shrink-0" />
                        )}
                        <span className="truncate font-mono text-xs">{entry.name}</span>
                      </span>
                      {entry.size !== null && (
                        <span className="text-[11px] font-mono text-[#8A8A84] tabular-nums shrink-0">
                          {formatBytes(entry.size)}
                        </span>
                      )}
                    </button>
                  );
                })}
              </div>
            )}
          </aside>
          )}

          {/* Right Code Viewport with Line-number Gutter */}
          <section className="flex-1 min-w-0 flex flex-col bg-white">
            {!selectedBlob ? (
              <div className="flex-1 flex items-center justify-center text-xs font-mono text-[#8A8A84]">
                选择左侧文件以浏览或编辑源码
              </div>
            ) : blobQuery.isLoading ? (
              <LoadingBlock />
            ) : blobQuery.error ? (
              <div className="p-6">
                <ErrorAlert error={blobQuery.error} />
              </div>
            ) : (
              <div className="flex-1 flex flex-col min-h-0">
                <div className="h-10 px-5 border-b border-[#E8E8E5] flex items-center justify-between gap-3 bg-white">
                  <div className="flex items-center gap-2.5 min-w-0">
                    <span className="font-mono text-xs font-medium text-[#161615] truncate">{selectedBlob.path}</span>
                    {blobQuery.data && (
                      <span className="text-[11px] font-mono text-[#8A8A84] tabular-nums">
                        {codeLines.length} 行 · {formatBytes(blobQuery.data.size)}
                      </span>
                    )}
                  </div>
                  {canWrite && (
                    <div className="flex items-center gap-1.5">
                      {editingText === null ? (
                        <Button size="sm" variant="secondary" onClick={() => setEditingText(decodedBlob)}>
                          <Edit3 className="w-3 h-3" />
                          编辑
                        </Button>
                      ) : (
                        <>
                          <Button size="sm" variant="secondary" onClick={() => setEditingText(null)}>
                            取消
                          </Button>
                          <Button
                            size="sm"
                            onClick={() => {
                              stageChange({ op: 'upsert', path: selectedBlob.path, text: editingText });
                              setEditingText(null);
                            }}
                          >
                            加入暂存
                          </Button>
                        </>
                      )}
                      <Button
                        size="sm"
                        variant="ghost"
                        onClick={() => stageChange({ op: 'delete', path: selectedBlob.path })}
                        title="暂存删除"
                      >
                        <Trash2 className="w-3.5 h-3.5 text-[#BE123C]" />
                      </Button>
                    </div>
                  )}
                </div>

                {editingText !== null ? (
                  <textarea
                    value={editingText}
                    onChange={(e) => setEditingText(e.target.value)}
                    className="flex-1 w-full p-5 font-mono text-[13px] leading-6 text-[#161615] focus:outline-none resize-none"
                  />
                ) : (
                  <div className="flex-1 overflow-auto font-mono text-[12.5px] leading-6">
                    <table className="w-full border-collapse">
                      <tbody>
                        {codeLines.map((line, idx) => (
                          <tr key={idx} className="hover:bg-[#F7F7F6]">
                            <td className="w-12 select-none text-right pr-4 pl-3 text-[#8A8A84] border-r border-[#E8E8E5] tabular-nums align-top">
                              {idx + 1}
                            </td>
                            <td className="pl-4 pr-6 text-[#161615] whitespace-pre">{line || ' '}</td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                )}
              </div>
            )}
          </section>
        </div>
      )}

      <Modal open={openNewFile} title="新建文件并加入暂存" onClose={() => setOpenNewFile(false)} wide>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            stageChange({ op: 'upsert', path: newFilePath.trim(), text: newFileContent });
            setNewFilePath('');
            setNewFileContent('');
            setOpenNewFile(false);
          }}
          className="space-y-4"
        >
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">仓库内路径</label>
            <input
              required
              value={newFilePath}
              onChange={(e) => setNewFilePath(e.target.value)}
              placeholder="src/main.cpp"
              className="w-full px-3 py-1.5 border border-[#D4D4CF] rounded-xl text-sm font-mono"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">文件内容</label>
            <textarea
              rows={10}
              value={newFileContent}
              onChange={(e) => setNewFileContent(e.target.value)}
              className="w-full px-3 py-2 border border-[#D4D4CF] rounded-xl text-xs font-mono"
            />
          </div>
          <div className="flex justify-end gap-2">
            <Button type="button" variant="secondary" onClick={() => setOpenNewFile(false)}>
              取消
            </Button>
            <Button type="submit">加入暂存区</Button>
          </div>
        </form>
      </Modal>

      <Modal open={openCommitModal} title="批量原子提交 (CommitChanges)" onClose={() => setOpenCommitModal(false)} wide>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            commitMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={commitMutation.error} />
          <div className="text-xs text-[#52524E] space-y-1 bg-[#F7F7F6] p-3 rounded-xl border border-[#E8E8E5] font-mono">
            <div>branch: {selectedRef}</div>
            <div>expected_head_oid: {activeBranchObj?.oid || 'null'}</div>
          </div>

          <div className="space-y-1.5">
            {staged.map((c) => (
              <div
                key={c.path}
                className="flex items-center justify-between px-3 py-1.5 bg-[#F7F7F6] rounded border border-[#E8E8E5] text-xs font-mono"
              >
                <span className="flex items-center gap-2">
                  <Badge tone={c.op === 'delete' ? 'red' : 'green'}>{c.op}</Badge>
                  {c.path}
                </span>
                <button
                  type="button"
                  onClick={() => setStaged((prev) => prev.filter((x) => x.path !== c.path))}
                  className="text-[#8A8A84] hover:text-[#BE123C]"
                >
                  移除
                </button>
              </div>
            ))}
          </div>

          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">提交说明</label>
            <textarea
              required
              rows={3}
              value={commitMessage}
              onChange={(e) => setCommitMessage(e.target.value)}
              placeholder="feat: update configuration"
              className="w-full px-3 py-2 border border-[#D4D4CF] rounded-xl text-sm"
            />
          </div>

          <div className="flex justify-end gap-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCommitModal(false)}>
              取消
            </Button>
            <Button type="submit" disabled={commitMutation.isPending || staged.length === 0}>
              {commitMutation.isPending ? '提交中...' : '确认提交'}
            </Button>
          </div>
        </form>
      </Modal>
    </div>
  );
}
