import React, { useEffect, useRef, useState } from 'react';
import { Link, NavLink, Outlet, useLocation, useMatch, useNavigate } from 'react-router-dom';
import { useQuery } from '@tanstack/react-query';
import {
  Activity,
  ArrowLeft,
  BookOpen,
  Bot,
  Code2,
  Cpu,
  FileSearch,
  FolderGit2,
  FolderKanban,
  GitBranch,
  GitCommitHorizontal,
  LogOut,
  Package,
  PanelLeftClose,
  PanelLeftOpen,
  Paperclip,
  PlayCircle,
  Search,
  Server,
  Settings,
  User as UserIcon,
  Users,
  UsersRound,
} from 'lucide-react';
import { useAuth } from '../context/AuthContext';
import { projectsApi, reposApi } from '../api/endpoints';

const SIDEBAR_STORAGE_KEY = 'hub_sidebar_collapsed';

export function AppLayout() {
  const { user, logout } = useAuth();
  const navigate = useNavigate();
  const location = useLocation();
  const searchInputRef = useRef<HTMLInputElement>(null);
  const [query, setQuery] = useState('');
  const [collapsed, setCollapsed] = useState<boolean>(() => {
    try {
      return localStorage.getItem(SIDEBAR_STORAGE_KEY) === '1';
    } catch {
      return false;
    }
  });

  // Contextual route detection for Project & Repository sidebars
  const repoMatch = useMatch('/projects/:projectId/repos/:repoId/*');
  const projectMatch = useMatch('/projects/:projectId/*');
  const projectId = repoMatch?.params.projectId || projectMatch?.params.projectId || '';
  const repoId = repoMatch?.params.repoId || '';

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

  const toggleSidebar = () => {
    setCollapsed((prev) => {
      const next = !prev;
      try {
        localStorage.setItem(SIDEBAR_STORAGE_KEY, next ? '1' : '0');
      } catch {
        // ignore storage errors
      }
      return next;
    });
  };

  useEffect(() => {
    const onKeyDown = (e: KeyboardEvent) => {
      if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'b') {
        e.preventDefault();
        toggleSidebar();
      } else if ((e.metaKey || e.ctrlKey) && e.key.toLowerCase() === 'k') {
        e.preventDefault();
        searchInputRef.current?.focus();
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, []);

  const onSearch = (e: React.FormEvent) => {
    e.preventDefault();
    const q = query.trim();
    if (q) navigate(`/search?q=${encodeURIComponent(q)}`);
  };

  const navClass = ({ isActive }: { isActive: boolean }) =>
    `flex items-center ${collapsed ? 'justify-center px-0' : 'gap-2.5 px-3'} h-8 rounded-xl text-[13px] transition-all ${
      isActive
        ? 'bg-white text-[#161615] font-medium shadow-[0_1px_2px_rgba(0,0,0,0.04)] border border-[#E5E5E1]'
        : 'text-[#52524E] hover:bg-[#EAEAE6]/70 hover:text-[#161615] border border-transparent'
    }`;

  const repoBase = `/projects/${projectId}/repos/${repoId}`;
  const projectBase = `/projects/${projectId}`;

  return (
    <div className="min-h-screen flex bg-[#F3F3F0] text-[#161615] p-2 gap-2">
      {/* Collapsible Contextual Left Application Rail (232px <-> 52px) */}
      <aside
        className={`${
          collapsed ? 'w-[52px]' : 'w-[232px]'
        } shrink-0 bg-transparent flex flex-col justify-between select-none transition-[width] duration-150`}
      >
        <div className="min-h-0 flex-1 overflow-y-auto">
          {/* Workspace Brand Header */}
          <div
            className={`h-12 ${
              collapsed ? 'px-0 justify-center' : 'px-4 justify-between'
            } flex items-center`}
          >
            <Link
              to="/"
              title="Hub 工作区"
              className="flex items-center gap-2 font-semibold text-sm tracking-tight text-[#161615]"
            >
              <FolderGit2 className="w-4 h-4 text-[#161615] shrink-0" />
              {!collapsed && (
                <>
                  <span>Hub</span>
                  <span className="text-[11px] font-mono text-[#8A8A84] font-normal">v0.5</span>
                </>
              )}
            </Link>
            {!collapsed && <span className="w-1.5 h-1.5 rounded-full bg-[#15803D]" title="在线" />}
          </div>

          {/* Contextual Navigation Body */}
          <div className={`${collapsed ? 'p-1.5 space-y-3' : 'p-2.5 space-y-5'}`}>
            {repoId ? (
              /* Repository Context Sidebar */
              <>
                <div className="space-y-2">
                  <Link
                    to={`${projectBase}/repositories`}
                    title="返回工程仓库列表"
                    className={`flex items-center ${
                      collapsed ? 'justify-center px-0' : 'gap-2 px-2.5'
                    } h-7 rounded-xl text-xs text-[#8A8A84] hover:text-[#161615] hover:bg-[#EFEFEC] transition-colors`}
                  >
                    <ArrowLeft className="w-3.5 h-3.5 shrink-0" />
                    {!collapsed && (
                      <span className="truncate">
                        {projectQuery.data?.slug || '返回工程'}
                      </span>
                    )}
                  </Link>

                  {!collapsed && (
                    <div className="px-3 py-2 rounded-xl bg-white border border-[#E5E5E1] shadow-[0_1px_2px_rgba(0,0,0,0.03)]">
                      <div className="text-[13px] font-semibold text-[#161615] truncate">
                        {repoQuery.data?.name || repoId}
                      </div>
                      <div className="text-[11px] font-mono text-[#8A8A84] truncate">
                        {repoQuery.data?.default_branch || 'main'}
                      </div>
                    </div>
                  )}
                </div>

                <div>
                  {!collapsed && (
                    <div className="px-2.5 mb-1.5 text-[11px] font-medium text-[#8A8A84]">源码与内容</div>
                  )}
                  <nav className="space-y-0.5">
                    <NavLink to={`${repoBase}/code`} className={navClass} title="代码">
                      <Code2 className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>代码</span>}
                    </NavLink>
                    <NavLink to={`${repoBase}/commits`} className={navClass} title="提交与 Diff">
                      <GitCommitHorizontal className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>提交与 Diff</span>}
                    </NavLink>
                    <NavLink to={`${repoBase}/refs`} className={navClass} title="分支与标签">
                      <GitBranch className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>分支与标签</span>}
                    </NavLink>
                    <NavLink to={`${repoBase}/knowledge`} className={navClass} title="知识库">
                      <BookOpen className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>知识库</span>}
                    </NavLink>
                    <NavLink to={`${repoBase}/attachments`} className={navClass} title="仓库附件">
                      <Paperclip className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>附件</span>}
                    </NavLink>
                  </nav>
                </div>

                <div className={collapsed ? 'pt-2.5 border-t border-[#E8E8E5]' : ''}>
                  {!collapsed && (
                    <div className="px-2.5 mb-1.5 text-[11px] font-medium text-[#8A8A84]">交付流水线</div>
                  )}
                  <nav className="space-y-0.5">
                    <NavLink to={`${repoBase}/jobs`} className={navClass} title="构建 Job">
                      <PlayCircle className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>构建 Job</span>}
                    </NavLink>
                    <NavLink to={`${repoBase}/releases`} className={navClass} title="发布 Release">
                      <Package className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>发布 Release</span>}
                    </NavLink>
                  </nav>
                </div>

                <div className="pt-2.5 border-t border-[#E8E8E5]">
                  <nav className="space-y-0.5">
                    <NavLink to={`${repoBase}/settings`} className={navClass} title="仓库设置">
                      <Settings className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>仓库设置</span>}
                    </NavLink>
                  </nav>
                </div>
              </>
            ) : projectId ? (
              /* Project Context Sidebar */
              <>
                <div className="space-y-2">
                  <Link
                    to="/"
                    title="返回全部工程"
                    className={`flex items-center ${
                      collapsed ? 'justify-center px-0' : 'gap-2 px-2.5'
                    } h-7 rounded-xl text-xs text-[#8A8A84] hover:text-[#161615] hover:bg-[#EFEFEC] transition-colors`}
                  >
                    <ArrowLeft className="w-3.5 h-3.5 shrink-0" />
                    {!collapsed && <span>全部工程</span>}
                  </Link>

                  {!collapsed && (
                    <div className="px-3 py-2 rounded-xl bg-white border border-[#E5E5E1] shadow-[0_1px_2px_rgba(0,0,0,0.03)]">
                      <div className="text-[13px] font-semibold text-[#161615] truncate">
                        {projectQuery.data?.name || projectId}
                      </div>
                      <div className="text-[11px] font-mono text-[#8A8A84] truncate">
                        {projectQuery.data?.slug || ''}
                      </div>
                    </div>
                  )}
                </div>

                <div>
                  {!collapsed && (
                    <div className="px-2.5 mb-1.5 text-[11px] font-medium text-[#8A8A84]">工程视图</div>
                  )}
                  <nav className="space-y-0.5">
                    <NavLink to={`${projectBase}/repositories`} className={navClass} title="Git 仓库">
                      <FolderGit2 className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>Git 仓库</span>}
                    </NavLink>
                    <NavLink to={`${projectBase}/environments`} className={navClass} title="部署环境">
                      <Server className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>部署环境</span>}
                    </NavLink>
                    <NavLink to={`${projectBase}/members`} className={navClass} title="成员授权">
                      <Users className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>成员授权</span>}
                    </NavLink>
                  </nav>
                </div>

                <div className="pt-2.5 border-t border-[#E8E8E5]">
                  <nav className="space-y-0.5">
                    <NavLink to={`${projectBase}/settings`} className={navClass} title="工程设置">
                      <Settings className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>工程设置</span>}
                    </NavLink>
                  </nav>
                </div>
              </>
            ) : (
              /* Global Workspace Sidebar */
              <>
                <div>
                  {!collapsed && (
                    <div className="px-2.5 mb-1.5 text-[11px] font-medium text-[#8A8A84]">工作区</div>
                  )}
                  <nav className="space-y-0.5">
                    <NavLink to="/" end className={navClass} title="工程与仓库">
                      <FolderKanban className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>工程与仓库</span>}
                    </NavLink>
                    <NavLink to="/search" className={navClass} title="跨仓库知识库">
                      <Search className="w-4 h-4 shrink-0" />
                      {!collapsed && <span>跨仓库知识库</span>}
                    </NavLink>
                  </nav>
                </div>

                {user?.is_admin && (
                  <div className={collapsed ? 'pt-3 border-t border-[#E8E8E5]' : ''}>
                    {!collapsed && (
                      <div className="px-2.5 mb-1.5 text-[11px] font-medium text-[#8A8A84]">系统治理</div>
                    )}
                    <nav className="space-y-0.5">
                      <NavLink to="/admin/users" className={navClass} title="用户账号">
                        <Users className="w-4 h-4 shrink-0" />
                        {!collapsed && <span>用户账号</span>}
                      </NavLink>
                      <NavLink to="/admin/teams" className={navClass} title="团队成员">
                        <UsersRound className="w-4 h-4 shrink-0" />
                        {!collapsed && <span>团队成员</span>}
                      </NavLink>
                      <NavLink to="/admin/service-accounts" className={navClass} title="Agent 令牌">
                        <Bot className="w-4 h-4 shrink-0" />
                        {!collapsed && <span>Agent 令牌</span>}
                      </NavLink>
                      <NavLink to="/admin/runners" className={navClass} title="Runner 节点">
                        <Cpu className="w-4 h-4 shrink-0" />
                        {!collapsed && <span>Runner 节点</span>}
                      </NavLink>
                      <NavLink to="/admin/audit" className={navClass} title="审计日志">
                        <FileSearch className="w-4 h-4 shrink-0" />
                        {!collapsed && <span>审计日志</span>}
                      </NavLink>
                      <NavLink to="/admin/system" className={navClass} title="健康与 SSH CA">
                        <Activity className="w-4 h-4 shrink-0" />
                        {!collapsed && <span>健康与 SSH CA</span>}
                      </NavLink>
                    </nav>
                  </div>
                )}
              </>
            )}
          </div>
        </div>

        {/* Bottom Account Strip */}
        <div
          className={`${
            collapsed ? 'p-1.5 flex-col gap-1' : 'p-2.5 justify-between gap-2'
          } border-t border-[#E8E8E5] flex items-center`}
        >
          <Link
            to="/settings/profile"
            title={`${user?.username || '个人设置'}`}
            className={`flex items-center ${
              collapsed ? 'justify-center w-8 h-8' : 'gap-2 px-2 py-1.5 flex-1 min-w-0'
            } rounded-xl text-xs hover:bg-[#EAEAE6]/70 ${
              location.pathname === '/settings/profile' ? 'bg-[#EAEAE6] font-medium' : 'text-[#52524E]'
            }`}
          >
            <UserIcon className="w-3.5 h-3.5 shrink-0" />
            {!collapsed && (
              <>
                <span className="truncate text-[#161615] font-medium">{user?.username}</span>
                {user?.is_admin && <span className="text-[10px] font-mono text-[#8A8A84]">admin</span>}
              </>
            )}
          </Link>
          <button
            onClick={() => void logout()}
            className="p-1.5 rounded-xl text-[#8A8A84] hover:text-[#161615] hover:bg-[#EFEFEC]"
            title="退出登录"
          >
            <LogOut className="w-3.5 h-3.5" />
          </button>
        </div>
      </aside>

      {/* Main Right Workspace */}
      <div className="flex-1 min-w-0 flex flex-col bg-white rounded-2xl border border-[#E5E5E1] shadow-[0_1px_3px_rgba(0,0,0,0.03)] overflow-hidden">
        {/* Top Utility Bar (48px, hairline border) */}
        <header className="h-12 px-4 border-b border-[#E8E8E5] flex items-center justify-between gap-4 bg-white sticky top-0 z-20">
          <div className="flex items-center gap-2.5 min-w-0">
            <button
              type="button"
              onClick={toggleSidebar}
              className="p-1.5 rounded-xl text-[#52524E] hover:text-[#161615] hover:bg-[#F3F3F0] transition-colors shrink-0"
              title={collapsed ? '展开侧边栏 (⌘B)' : '收起侧边栏 (⌘B)'}
              aria-label={collapsed ? '展开侧边栏' : '收起侧边栏'}
            >
              {collapsed ? (
                <PanelLeftOpen className="w-4 h-4" />
              ) : (
                <PanelLeftClose className="w-4 h-4" />
              )}
            </button>
            <div className="text-xs font-mono text-[#8A8A84] truncate">
              {location.pathname === '/'
                ? 'workspace / projects'
                : location.pathname.replace(/^\//, '').replace(/\//g, ' / ')}
            </div>
          </div>

          <form onSubmit={onSearch} className="relative w-72">
            <Search className="w-3.5 h-3.5 text-[#8A8A84] absolute left-2.5 top-1/2 -translate-y-1/2" />
            <input
              ref={searchInputRef}
              value={query}
              onChange={(e) => setQuery(e.target.value)}
              placeholder="检索知识库..."
              className="w-full h-8 bg-[#F3F3F0] border border-transparent rounded-full pl-8 pr-10 text-xs text-[#161615] placeholder-[#8A8A84] focus:bg-white focus:outline-none focus:border-[#0B63CE]"
            />
            <kbd className="absolute right-2 top-1/2 -translate-y-1/2 text-[10px] font-mono text-[#8A8A84] bg-white border border-[#E5E5E1] rounded-full px-1.5">
              ⌘K
            </kbd>
          </form>
        </header>

        <main className="flex-1 min-w-0 flex flex-col">
          <Outlet />
        </main>
      </div>
    </div>
  );
}
