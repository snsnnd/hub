import React, { createContext, useContext } from 'react';
import { Link, Outlet, useParams } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import { ChevronRight } from 'lucide-react';
import { projectsApi } from '../../api/endpoints';
import type { Project } from '../../api/types';
import { ErrorAlert, LoadingBlock, StatusBadge } from '../../components/ui';

interface ProjectContextValue {
  project: Project;
  actions: Set<string>;
  can: (action: string) => boolean;
}

const ProjectContext = createContext<ProjectContextValue | null>(null);

export function useProjectContext() {
  const ctx = useContext(ProjectContext);
  if (!ctx) throw new Error('useProjectContext must be used inside ProjectLayout');
  return ctx;
}

export function ProjectLayout() {
  const { projectId = '' } = useParams();

  const projectQuery = useQuery({
    queryKey: ['project', projectId],
    queryFn: () => projectsApi.get(projectId),
    enabled: Boolean(projectId),
  });

  const capQuery = useQuery({
    queryKey: ['project-capabilities', projectId],
    queryFn: () => projectsApi.capabilities(projectId),
    enabled: Boolean(projectId),
  });

  if (projectQuery.isLoading) return <LoadingBlock />;
  if (projectQuery.error || !projectQuery.data) {
    return (
      <div className="p-6">
        <ErrorAlert error={projectQuery.error} />
      </div>
    );
  }

  const project = projectQuery.data;
  const actions = new Set(capQuery.data?.actions || []);
  const can = (action: string) => actions.has(action);

  return (
    <ProjectContext.Provider value={{ project, actions, can }}>
      <div className="flex-1 flex flex-col min-h-0">
        <div className="px-6 py-2.5 border-b border-[#E8E8E5] bg-white flex items-center justify-between gap-4">
          <div className="flex items-center gap-2 text-xs min-w-0">
            <Link to="/" className="text-[#8A8A84] hover:text-[#161615] shrink-0">
              工程
            </Link>
            <ChevronRight className="w-3 h-3 text-[#8A8A84] shrink-0" />
            <span className="font-semibold text-[#161615] text-sm truncate">{project.name}</span>
            <span className="font-mono text-[#8A8A84]">{project.slug}</span>
            <StatusBadge state={project.state} />
          </div>
        </div>

        <div className="flex-1 flex flex-col min-h-0">
          <Outlet />
        </div>
      </div>
    </ProjectContext.Provider>
  );
}
