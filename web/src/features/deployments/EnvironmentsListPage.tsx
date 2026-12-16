import React, { useMemo, useState } from 'react';
import { Link, useParams } from 'react-router-dom';
import { keepPreviousData, useMutation, useQuery, useQueryClient } from '@tanstack/react-query';
import { AlertTriangle, ArrowRight, Plus } from 'lucide-react';
import { environmentsApi } from '../../api/endpoints';
import { useProjectContext } from '../projects/ProjectLayout';
import {
  Badge,
  Button,
  EmptyState,
  ErrorAlert,
  LoadingBlock,
  Modal,
  SearchInput,
  StatusBadge,
  useDebouncedValue,
} from '../../components/ui';

function parseLabels(input: string): Record<string, string> {
  const labels: Record<string, string> = {};
  for (const item of input.split(',').map((value) => value.trim()).filter(Boolean)) {
    const separator = item.indexOf('=');
    if (separator <= 0 || separator === item.length - 1) {
      throw new Error('Runner Labels 必须使用 key=value 格式');
    }
    labels[item.slice(0, separator).trim()] = item.slice(separator + 1).trim();
  }
  return labels;
}

export function EnvironmentsListPage() {
  const { projectId = '' } = useParams();
  const { can } = useProjectContext();
  const qc = useQueryClient();

  const [selectedId, setSelectedId] = useState<string | null>(null);
  const [searchText, setSearchText] = useState('');
  const debouncedQ = useDebouncedValue(searchText, 220);

  const [openCreate, setOpenCreate] = useState(false);
  const [slug, setSlug] = useState('');
  const [name, setName] = useState('');
  const [description, setDescription] = useState('');
  const [platform, setPlatform] = useState('');
  const [labelsInput, setLabelsInput] = useState('');

  const { data, isLoading, error } = useQuery({
    queryKey: ['project-envs', projectId, debouncedQ],
    queryFn: () => environmentsApi.list(projectId, undefined, debouncedQ),
    placeholderData: keepPreviousData,
  });

  const envs = useMemo(() => {
    const raw = data?.items ?? [];
    const q = debouncedQ.trim().toLowerCase();
    if (!q) return raw;
    return raw.filter(
      (e) =>
        e.name.toLowerCase().includes(q) ||
        e.slug.toLowerCase().includes(q) ||
        (e.description || '').toLowerCase().includes(q) ||
        (e.target_platform || '').toLowerCase().includes(q) ||
        Object.entries(e.target_labels).some(([key, value]) =>
          `${key}=${value}`.toLowerCase().includes(q)
        )
    );
  }, [data?.items, debouncedQ]);

  const activeEnv = useMemo(
    () => envs.find((e) => e.id === selectedId) ?? envs[0] ?? null,
    [envs, selectedId]
  );

  const createMutation = useMutation({
    mutationFn: () => {
      const labels = parseLabels(labelsInput);
      return environmentsApi.create(projectId, {
        slug: slug.trim(),
        name: name.trim(),
        description: description.trim(),
        target_platform: platform.trim() || undefined,
        target_labels: labels,
      });
    },
    onSuccess: (created) => {
      void qc.invalidateQueries({ queryKey: ['project-envs', projectId] });
      setOpenCreate(false);
      setSelectedId(created.id);
      setSlug('');
      setName('');
      setDescription('');
      setPlatform('');
      setLabelsInput('');
    },
  });

  return (
    <div className="flex-1 flex flex-col min-h-0">
      <div className="px-6 py-3 border-b border-[#E8E8E5] flex flex-wrap items-center justify-between gap-3 bg-white">
        <div className="flex items-center gap-2.5">
          <h2 className="text-sm font-semibold text-[#161615]">部署环境</h2>
          {data && <span className="text-xs font-mono text-[#8A8A84] tabular-nums">{envs.length}</span>}
        </div>
        <div className="flex items-center gap-2.5">
          <SearchInput
            value={searchText}
            onChange={setSearchText}
            placeholder="搜索环境 / 工控机、平台或标签..."
            className="w-60"
          />
          {can('project.manage') && (
            <Button size="sm" onClick={() => setOpenCreate(true)}>
              <Plus className="w-3.5 h-3.5" />
              新建环境
            </Button>
          )}
        </div>
      </div>

      {error && (
        <div className="px-6 pt-4">
          <ErrorAlert error={error} />
        </div>
      )}

      {isLoading ? (
        <LoadingBlock />
      ) : envs.length === 0 ? (
        <div className="p-6">
          <EmptyState
            title={debouncedQ.trim() ? '未找到匹配的部署环境' : '暂无部署环境'}
            description={
              debouncedQ.trim()
                ? '请尝试更换环境名、Slug、目标平台或标签关键字。'
                : '创建 staging / production 环境，绑定目标 Runner 平台与标签。'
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
                  <th className="py-2 pl-6 pr-3 font-medium">环境名称</th>
                  <th className="py-2 px-3 font-medium">状态</th>
                  <th className="py-2 px-3 font-medium">Runner 路由</th>
                  <th className="py-2 pl-3 pr-6 font-medium text-right">当前 Release</th>
                </tr>
              </thead>
              <tbody className="divide-y divide-[#E8E8E5]">
                {envs.map((env) => {
                  const selected = activeEnv?.id === env.id;
                  return (
                    <tr
                      key={env.id}
                      onClick={() => setSelectedId(env.id)}
                      className={`cursor-pointer transition-colors ${
                        selected ? 'bg-[#F2F2EE]' : 'hover:bg-[#F7F7F6]'
                      }`}
                    >
                      <td className="py-3 pl-6 pr-3">
                        <div className="flex items-center gap-2">
                          <span
                            className={`w-1.5 h-1.5 rounded-full shrink-0 ${
                              selected ? 'bg-[#0B63CE]' : 'bg-transparent'
                            }`}
                          />
                          <div>
                            <div className="font-medium text-[#161615] flex items-center gap-1.5">
                              {env.name}
                              {env.state === 'unknown' && (
                                <AlertTriangle className="w-3.5 h-3.5 text-[#C81E1E]" />
                              )}
                            </div>
                            <div className="text-[11px] font-mono text-[#8A8A84]">{env.slug}</div>
                          </div>
                        </div>
                      </td>
                      <td className="py-3 px-3">
                        <StatusBadge state={env.state} />
                      </td>
                      <td className="py-3 px-3">
                        <div className="flex flex-wrap gap-1">
                          {env.target_platform && <Badge tone="blue">{env.target_platform}</Badge>}
                          {Object.entries(env.target_labels).map(([key, value]) => (
                            <Badge key={key}>{key}={value}</Badge>
                          ))}
                        </div>
                      </td>
                      <td className="py-3 pl-3 pr-6 text-right font-mono text-xs text-[#52524E] tabular-nums">
                        {env.current_release_id ? `${env.current_release_id.slice(0, 8)}…` : '未部署'}
                      </td>
                    </tr>
                  );
                })}
              </tbody>
            </table>
          </div>

          <aside className="lg:col-span-4 bg-[#F7F7F6]/60 p-6 flex flex-col justify-between gap-6">
            {activeEnv && (
              <>
                <div className="space-y-4">
                  <div>
                    <div className="flex items-center justify-between gap-2">
                      <span className="text-[11px] font-mono text-[#8A8A84]">{activeEnv.slug}</span>
                      <StatusBadge state={activeEnv.state} />
                    </div>
                    <h3 className="text-base font-semibold text-[#161615] mt-1">{activeEnv.name}</h3>
                    <p className="text-xs text-[#52524E] mt-2 leading-relaxed">
                      {activeEnv.description || '未填写环境说明。'}
                    </p>
                  </div>

                  {activeEnv.state === 'unknown' && (
                    <div className="px-3 py-2.5 rounded-xl bg-[#FEF2F2] border border-[#FECACA] text-xs text-[#991B1B] flex items-start gap-2">
                      <AlertTriangle className="w-3.5 h-3.5 shrink-0 mt-0.5" />
                      <span>租约过期导致状态冻结，新部署已阻塞，需进入控制台执行人工对账。</span>
                    </div>
                  )}

                  <div className="border-t border-[#E8E8E5] pt-4 space-y-2 text-[11px] font-mono text-[#52524E]">
                    <div className="flex justify-between gap-2">
                      <span className="text-[#8A8A84]">Current</span>
                      <span className="truncate max-w-[180px]">{activeEnv.current_release_id || '未部署'}</span>
                    </div>
                    <div className="flex justify-between gap-2">
                      <span className="text-[#8A8A84]">Previous</span>
                      <span className="truncate max-w-[180px]">{activeEnv.previous_release_id || '-'}</span>
                    </div>
                  </div>
                </div>

                <Link
                  to={`/projects/${projectId}/environments/${activeEnv.id}`}
                  className="flex items-center justify-between px-3 py-2.5 rounded-xl bg-[#18181B] hover:bg-[#27272A] text-white text-xs font-medium transition-colors"
                >
                  <span>进入部署与 SSH 控制台</span>
                  <ArrowRight className="w-3.5 h-3.5" />
                </Link>
              </>
            )}
          </aside>
        </div>
      )}

      <Modal open={openCreate} title="新建部署环境" onClose={() => setOpenCreate(false)}>
        <form
          onSubmit={(e) => {
            e.preventDefault();
            createMutation.mutate();
          }}
          className="space-y-4"
        >
          <ErrorAlert error={createMutation.error} />
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">Slug</label>
            <input
              required
              value={slug}
              onChange={(e) => setSlug(e.target.value)}
              placeholder="staging"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">环境名称</label>
            <input
              required
              value={name}
              onChange={(e) => setName(e.target.value)}
              placeholder="预发环境"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">目标 Platform（可选）</label>
            <input
              value={platform}
              onChange={(e) => setPlatform(e.target.value)}
              placeholder="linux/amd64"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
            />
          </div>
          <div>
            <label className="block text-xs font-medium text-[#52524E] mb-1">目标 Runner Labels（逗号分隔的 key=value）</label>
            <input
              value={labelsInput}
              onChange={(e) => setLabelsInput(e.target.value)}
              placeholder="tier=prod, accelerator=gpu"
              className="w-full h-9 px-3 border border-[#D4D4CF] rounded-xl text-sm font-mono focus:outline-none focus:border-[#0B63CE]"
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
              {createMutation.isPending ? '创建中...' : '创建环境'}
            </Button>
          </div>
        </form>
      </Modal>
    </div>
  );
}
