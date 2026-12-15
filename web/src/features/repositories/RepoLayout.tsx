import React, { createContext, useContext } from 'react';
import { Link, Outlet, useParams } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { AlertTriangle, ChevronRight } from 'lucide-react';
import { projectsApi, reposApi } from '../../api/endpoints';
import type { Project, Repository } from '../../api/types';
import { CopyButton, ErrorAlert, LoadingBlock, StatusBadge } from '../../components/ui';

interface RepoContextValue {
  project: Project;
  repo: Repository;
  actions: Set<string>;
  can: (action: string) => boolean;
}

const RepoContext = createContext<RepoContextValue | null>(null);

export function useRepoContext() {
  const ctx = useContext(RepoContext);
  if (!ctx) throw new Error('useRepoContext must be used inside RepoLayout');
  return ctx;
}

export function RepoLayout() {
  const { projectId = '', repoId = '' } = useParams();

  const projectQuery = useQuery({
    queryKey: ['project', projectId],
    queryFn: () => projectsApi.get(projectId),
    enabled: Boolean(projectId),
  });
  const repoQuery = useQuery({
    queryKey: ['repo', repoId],
    queryFn: () => reposApi.get(repoId),
    enabled: Boolean(repoId),
  });
  const capQuery = useQuery({
    queryKey: ['project-capabilities', projectId],
    queryFn: () => projectsApi.capabilities(projectId),
    enabled: Boolean(projectId),
  });

  if (projectQuery.isLoading || repoQuery.isLoading) return <LoadingBlock />;
  if (projectQuery.error || repoQuery.error || !projectQuery.data || !repoQuery.data) {
    return (
      <div className="p-6">
        <ErrorAlert error={projectQuery.error || repoQuery.error} />
      </div>
    );
  }

  const project = projectQuery.data;
  const repo = repoQuery.data;
  const actions = new Set(capQuery.data?.actions || []);
  const can = (a: string) => actions.has(a);
  const fullCloneUrl =
    window.location.protocol === 'http:' || window.location.protocol === 'https:'
      ? `${window.location.origin}${repo.clone_url}`
      : `http://hub.internal${repo.clone_url}`;

  return (
    <RepoContext.Provider value={{ project, repo, actions, can }}>
      <div className="flex-1 flex flex-col min-h-0">
        {/* Compact Single-Row Repository Context Strip (navigation now lives in left rail) */}
        <div className="px-6 py-2.5 border-b border-[#E8E8E5] bg-white flex items-center justify-between gap-4 flex-wrap">
          <div className="flex items-center gap-2 text-xs min-w-0">
            <Link to="/" className="text-[#8A8A84] hover:text-[#161615] shrink-0">
              工程
            </Link>
            <ChevronRight className="w-3 h-3 text-[#8A8A84] shrink-0" />
            <Link
              to={`/projects/${projectId}/repositories`}
              className="text-[#8A8A84] hover:text-[#161615] font-mono truncate"
            >
              {project.slug}
            </Link>
            <ChevronRight className="w-3 h-3 text-[#8A8A84] shrink-0" />
            <span className="font-semibold text-[#161615] text-sm truncate">{repo.name}</span>
            <StatusBadge state={repo.state} />
          </div>

          <div className="flex items-center gap-2 bg-[#F7F7F6] border border-[#E8E8E5] rounded-xl pl-2.5 pr-1 py-0.5 shrink-0">
            <code className="text-xs font-mono text-[#52524E] truncate max-w-[260px]">{fullCloneUrl}</code>
            <CopyButton text={fullCloneUrl} label="Clone" />
          </div>
        </div>

        {repo.state === 'archived' && (
          <div className="px-6 py-2 border-b border-[#FDE68A] bg-[#FFFBEB] text-[#92400E] text-xs flex items-center gap-2">
            <AlertTriangle className="w-3.5 h-3.5 shrink-0" />
            <span>该仓库已归档，当前仅允许只读访问。</span>
          </div>
        )}

        {repo.state === 'reconciling' && (
          <div className="px-6 py-2 border-b border-[#FECACA] bg-[#FEF2F2] text-[#991B1B] text-xs flex items-center gap-2">
            <AlertTriangle className="w-3.5 h-3.5 shrink-0" />
            <span>仓库正在对账恢复中，暂不可写入。</span>
          </div>
        )}

        <div className="flex-1 flex flex-col min-h-0">
          <Outlet key={repo.id} />
        </div>
      </div>
    </RepoContext.Provider>
  );
}
