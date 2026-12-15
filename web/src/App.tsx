import React from 'react';
import { BrowserRouter, HashRouter, Navigate, Route, Routes, useLocation } from 'react-router-dom';
import { QueryClient, QueryClientProvider } from '@tanstack/react-query';
import { AuthProvider, useAuth } from './context/AuthContext';
import { LoadingBlock } from './components/ui';
import { AppLayout } from './layouts/AppLayout';
import { LoginPage } from './features/auth/LoginPage';
import { ProfilePage } from './features/auth/ProfilePage';
import { GlobalSearchPage } from './features/knowledge/GlobalSearchPage';
import { ProjectsListPage } from './features/projects/ProjectsListPage';
import { ProjectLayout } from './features/projects/ProjectLayout';
import { ProjectReposPage } from './features/projects/ProjectReposPage';
import { ProjectMembersPage } from './features/projects/ProjectMembersPage';
import { ProjectSettingsPage } from './features/projects/ProjectSettingsPage';
import { EnvironmentsListPage } from './features/deployments/EnvironmentsListPage';
import { EnvironmentDetailPage } from './features/deployments/EnvironmentDetailPage';
import { RepoLayout } from './features/repositories/RepoLayout';
import { RepoCodePage } from './features/repositories/RepoCodePage';
import { RepoCommitsPage } from './features/repositories/RepoCommitsPage';
import { RepoRefsPage } from './features/repositories/RepoRefsPage';
import { RepoSettingsPage } from './features/repositories/RepoSettingsPage';
import { RepoKnowledgePage } from './features/knowledge/RepoKnowledgePage';
import { RepoAttachmentsPage } from './features/attachments/RepoAttachmentsPage';
import { RepoJobsPage } from './features/automation/RepoJobsPage';
import { RepoReleasesPage } from './features/automation/RepoReleasesPage';
import { AdminLayout } from './features/admin/AdminLayout';
import { AdminUsersPage } from './features/admin/AdminUsersPage';
import { AdminTeamsPage } from './features/admin/AdminTeamsPage';
import { AdminServiceAccountsPage } from './features/admin/AdminServiceAccountsPage';
import { AdminRunnersPage } from './features/admin/AdminRunnersPage';
import { AdminAuditPage } from './features/admin/AdminAuditPage';
import { AdminSystemPage } from './features/admin/AdminSystemPage';

const queryClient = new QueryClient({
  defaultOptions: {
    queries: {
      retry: 1,
      refetchOnWindowFocus: false,
    },
  },
});

function RequireAuth({ children }: { children: React.ReactNode }) {
  const { user, loading } = useAuth();
  const location = useLocation();

  if (loading) {
    return (
      <div className="min-h-screen flex items-center justify-center">
        <LoadingBlock text="正在恢复会话..." />
      </div>
    );
  }
  if (!user) {
    return <Navigate to="/login" state={{ from: location.pathname + location.search }} replace />;
  }
  return <>{children}</>;
}

export function App() {
  const Router = window.location.protocol === 'http:' || window.location.protocol === 'https:' ? BrowserRouter : HashRouter;
  return (
    <QueryClientProvider client={queryClient}>
      <AuthProvider>
        <Router>
          <Routes>
            <Route path="/login" element={<LoginPage />} />
            <Route
              path="/"
              element={
                <RequireAuth>
                  <AppLayout />
                </RequireAuth>
              }
            >
              <Route index element={<ProjectsListPage />} />
              <Route path="search" element={<GlobalSearchPage />} />
              <Route path="settings/profile" element={<ProfilePage />} />

              <Route path="projects/:projectId" element={<ProjectLayout />}>
                <Route index element={<Navigate to="repositories" replace />} />
                <Route path="repositories" element={<ProjectReposPage />} />
                <Route path="environments" element={<EnvironmentsListPage />} />
                <Route path="environments/:envId" element={<EnvironmentDetailPage />} />
                <Route path="members" element={<ProjectMembersPage />} />
                <Route path="settings" element={<ProjectSettingsPage />} />
              </Route>

              <Route path="projects/:projectId/repos/:repoId" element={<RepoLayout />}>
                <Route index element={<Navigate to="code" replace />} />
                <Route path="code" element={<RepoCodePage />} />
                <Route path="commits" element={<RepoCommitsPage />} />
                <Route path="refs" element={<RepoRefsPage />} />
                <Route path="knowledge" element={<RepoKnowledgePage />} />
                <Route path="attachments" element={<RepoAttachmentsPage />} />
                <Route path="jobs" element={<RepoJobsPage />} />
                <Route path="releases" element={<RepoReleasesPage />} />
                <Route path="settings" element={<RepoSettingsPage />} />
              </Route>

              <Route path="admin" element={<AdminLayout />}>
                <Route index element={<Navigate to="users" replace />} />
                <Route path="users" element={<AdminUsersPage />} />
                <Route path="teams" element={<AdminTeamsPage />} />
                <Route path="service-accounts" element={<AdminServiceAccountsPage />} />
                <Route path="runners" element={<AdminRunnersPage />} />
                <Route path="audit" element={<AdminAuditPage />} />
                <Route path="system" element={<AdminSystemPage />} />
              </Route>

              <Route path="*" element={<Navigate to="/" replace />} />
            </Route>
          </Routes>
        </Router>
      </AuthProvider>
    </QueryClientProvider>
  );
}
