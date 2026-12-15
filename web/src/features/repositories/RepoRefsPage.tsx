import React, { useMemo, useState } from 'react';
import { useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { GitBranch, Plus, Tag, Trash2 } from 'lucide-react';
import { reposApi } from '../../api/endpoints';
import { useRepoContext } from './RepoLayout';
import { Badge, Button, CopyButton, EmptyState, ErrorAlert, LoadingBlock, Modal } from '../../components/ui';

export function RepoRefsPage() {
  const { repo, can } = useRepoContext();
  const qc = useQueryClient();

  const [selectedName, setSelectedName] = useState<string | null>(null);
  const [openCreate, setOpenCreate] = useState(false);
  const [name, setName] = useState('refs/heads/');
  const [oid, setOid] = useState('');

  const { data, isLoading, error } = useQuery({
    queryKey: ['repo-refs', repo.id],
    queryFn: () => reposApi.listRefs(repo.id),
  });

  const refs = data?.items ?? [];
  const activeRef = useMemo(
    () => refs.find((r) => r.name === selectedName) ?? refs[0] ?? null,
    [refs, selectedName]
  );

  const createMutation = useMutation({
    mutationFn: () => reposApi.createRef(repo.id, { name: name.trim(), oid: oid.trim() }),
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['repo-refs', repo.id] });
      setOpenCreate(false);
      setSelectedName(created.name);
      setName('refs/heads/');
      setOid('');
    },
  });

  const deleteMutation = useMutation({
    mutationFn: ({ refName, expectedOid }: { refName: string; expectedOid: string }) =>
      reposApi.deleteRef(repo.id, { name: refName, expected_oid: expectedOid }),
    onSuccess: () => {
      void qc.invalidateQueries({ queryKey: ['repo-refs', repo.id] });
    },
  });

  const canManage = can('repository.refs.manage') && repo.state === 'ready';

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">分支与标签</h2>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{refs.length}</span>}
        </div>
        {canManage && (
          <Button size="sm" onClick={() => setOpenCreate(true)}>
            <Plus className="w-3.5 h-3.5" />
            创建分支 / 标签
          </Button>
        )}
      </div>

      {(error || deleteMutation.error) && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error || deleteMutation.error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : refs.length === 0 ? (
        <EmptyState title="暂无分支或标签" />
      ) : (
        <div className="flex-1 grid grid-cols-1 lg:grid-cols-12 min-h-0">
          <div className="lg:col-span-8 lg:border-r border-[#E8E8E5] overflow-x-auto">
            <table className="w-full text-sm border-collapse">
              <thead>
                <tr className="border-b border-[#E8E8E5] bg-[#F7F7F6] text-[11px] font-medium text-[#8A8A84] text-left">
                  <th className="py-2 pl-6 pr-3 font-medium">Ref 名称</th>
                  <th className="py-2 px-3 font-medium">类型</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">目标 OID</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {refs.map((r) => {
                  const isDefault = r.name === `refs/heads/${repo.default_branch}`;
                  const selected = activeRef?.name === r.name;
                  return (
                    <tr
                      key={r.name}
                      onClick={() => setSelectedName(r.name)}
                      className={`cursor-pointer transition-colors ${
                        selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-2.5 pl-6 pr-3">
                        <div className="flex items-center gap-2 min-w-0">
                          <span
                            className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                              selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          {r.type === 'branch' ? (
                            <GitBranch className="w-3.5 h-3.5 text-[#52524E] shrink-0" />
                          ) : (
                            <Tag className="w-3.5 h-3.5 text-[#B45309] shrink-0" />
                          )}
                          <span className="font-mono text-xs text-[#161615] truncate">{r.name}</span>
                          {isDefault && <Badge tone="blue">默认</Badge>}
                        </div>
                      </td>
                      <td className="py-2.5 px-3">
                        <Badge>{r.type}</Badge>
                      </td>
                      <td className="py-2.5 pl-3 pr-6 text-right font-mono text-xs text-[#8A8A84] tabular-nums">
                        {r.oid.slice(0, 12)}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeRef && (
              <>
                <div className="space-y-4">
                  <div className="flex items-center justify-between gap-2">
                    <Badge>{activeRef.type}</Badge>
                    {activeRef.name === `refs/heads/${repo.default_branch}` && <Badge tone="blue">默认分支</Badge>}
                  </div>
                  <div className="font-mono text-sm font-semibold text-[#161615] break-all">
                    {activeRef.name}
                  </div>
                  <div className="border-t border-[#E8E8E5] pt-4 space-y-1.5">
                    <div className="text-[11px] font-medium text-[#8A8A84]">完整 Commit OID</div>
                    <div className="flex items-center justify-between gap-2 px-2.5 py-2 bg-white border border-[#E8E8E5] rounded-xl">
                      <code className="font-mono text-[11px] text-[#161615] truncate">{activeRef.oid}</code>
                      <CopyButton text={activeRef.oid} label="复制" />
                    </div>
                  </div>
                </div>

                {canManage && activeRef.name !== `refs/heads/${repo.default_branch}` && (
                  <div className="border-t border-[#E8E8E5] pt-4 flex justify-end">
                    <Button
                      variant="danger"
                      size="sm"
                      disabled={deleteMutation.isPending}
                      onClick={() =>
                        deleteMutation.mutate({ refName: activeRef.name, expectedOid: activeRef.oid })
                      }
                    >
                      <Trash2 className="w-3.5 h-3.5" />
                      删除此 Ref
                    </Button>
                  </div>
                )}
              </>
            )}
          </aside>
        </div>
      )}

      <Modal open={openCreate} title="创建分支或标签" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">
              完整 Ref 名称（如 refs/heads/dev 或 refs/tags/v1.0.0）
            </label>
            <input
              required
              value={name}
              onChange={(e) => setName(e.target.value)}
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">目标 Commit OID（40 位十六进制）</label>
            <input
              required
              value={oid}
              onChange={(e) => setOid(e.target.value)}
              placeholder="40-char commit sha1"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div className="flex justify-end gap-2 pt-2">
            <Button type="button" variant="secondary" onClick={() => setOpenCreate(false)}>
              取消
            </Button>
            <Button type="submit" disabled={createMutation.isPending}>
              {createMutation.isPending ? '创建中...' : '创建'}
            </Button>
          </div>
        </form>
      </Modal>
    </div>
  );
}
