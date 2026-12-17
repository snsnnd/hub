import { HubApiError, apiFetch, buildQuery, getToken, uploadWithProgress } from './client';
import type {
  AgentScope,
  AgentToken,
  Attachment,
  AuditEvent,
  BlobContent,
  Capabilities,
  CommitChange,
  CommitDetail,
  CommitPage,
  CommitReceipt,
  CreatedAgentToken,
  CreatedJobRunner,
  Deployment,
  DiffResult,
  Environment,
  EnvironmentSshConfig,
  GitRef,
  GlobalKnowledgeSearch,
  Grant,
  IssuedSshCertificate,
  Job,
  JobArtifact,
  JobAttempt,
  JobLog,
  JobRunner,
  KnowledgeIndexStatus,
  KnowledgePage,
  KnowledgeSearch,
  KnowledgeTree,
  LoginResponse,
  Page,
  Project,
  ProjectRole,
  Readiness,
  Release,
  Repository,
  ServiceAccount,
  SshCaInfo,
  SshCertificate,
  Team,
  TreeListing,
  User,
} from './types';

export const authApi = {
  login: (username: string, password: string) =>
    apiFetch<LoginResponse>('/api/v1/auth/login', {
      method: 'POST',
      body: { username, password },
      skipAuth: true,
    }),
  logout: () => apiFetch<void>('/api/v1/auth/logout', { method: 'POST', responseType: 'void' }),
  me: () => apiFetch<User>('/api/v1/me'),
  changePassword: (current_password: string, new_password: string) =>
    apiFetch<void>('/api/v1/me/password', {
      method: 'POST',
      body: { current_password, new_password },
      responseType: 'void',
    }),
};

export const projectsApi = {
  list: (cursor?: string, limit = 50, q?: string, deleted?: boolean) =>
    apiFetch<Page<Project>>(`/api/v1/projects${buildQuery({ cursor, limit, q: q?.trim() || undefined, deleted: deleted ? 'true' : undefined })}`),
  get: (id: string) => apiFetch<Project>(`/api/v1/projects/${id}`),
  create: (body: { slug: string; name: string; description: string }) =>
    apiFetch<Project>('/api/v1/projects', { method: 'POST', body }),
  update: (id: string, version: number, body: { name?: string; description?: string }) =>
    apiFetch<Project>(`/api/v1/projects/${id}`, { method: 'PATCH', version, body }),
  delete: (id: string, version: number) =>
    apiFetch<void>(`/api/v1/projects/${id}`, { method: 'DELETE', version, responseType: 'void' }),
  restore: (id: string, version: number) =>
    apiFetch<Project>(`/api/v1/projects/${id}/restore`, { method: 'POST', version }),
  permanentDelete: (id: string) =>
    apiFetch<void>(`/api/v1/projects/${id}/permanent`, { method: 'DELETE', responseType: 'void' }),
  capabilities: (id: string) => apiFetch<Capabilities>(`/api/v1/projects/${id}/capabilities`),
  listGrants: (id: string, cursor?: string) =>
    apiFetch<Page<Grant>>(`/api/v1/projects/${id}/grants${buildQuery({ cursor })}`),
  createGrant: (
    id: string,
    body: { subject_type: 'user' | 'team' | 'service_account'; subject_id: string; role: ProjectRole }
  ) => apiFetch<Grant>(`/api/v1/projects/${id}/grants`, { method: 'POST', body }),
  deleteGrant: (grantId: string, version: number) =>
    apiFetch<void>(`/api/v1/grants/${grantId}`, { method: 'DELETE', version, responseType: 'void' }),
};

export const reposApi = {
  list: (projectId: string, cursor?: string, deleted?: boolean) =>
    apiFetch<Page<Repository>>(
      `/api/v1/projects/${projectId}/repositories${buildQuery({ cursor, deleted: deleted ? 'true' : undefined })}`
    ),
  create: (
    projectId: string,
    body: { slug: string; name: string; description?: string; default_branch?: string }
  ) => apiFetch<Repository>(`/api/v1/projects/${projectId}/repositories`, { method: 'POST', body }),
  get: (repoId: string) => apiFetch<Repository>(`/api/v1/repositories/${repoId}`),
  update: (
    repoId: string,
    version: number,
    body: { slug?: string; name?: string; description?: string; default_branch?: string }
  ) => apiFetch<Repository>(`/api/v1/repositories/${repoId}`, { method: 'PATCH', version, body }),
  archive: (repoId: string, version: number) =>
    apiFetch<Repository>(`/api/v1/repositories/${repoId}/archive`, { method: 'POST', version }),
  restore: (repoId: string, version: number) =>
    apiFetch<Repository>(`/api/v1/repositories/${repoId}/restore`, { method: 'POST', version }),
  delete: (repoId: string, version: number) =>
    apiFetch<void>(`/api/v1/repositories/${repoId}`, { method: 'DELETE', version, responseType: 'void' }),
  recover: (repoId: string, version: number) =>
    apiFetch<Repository>(`/api/v1/repositories/${repoId}/recover`, { method: 'POST', version }),
  listRefs: (repoId: string) => apiFetch<{ items: GitRef[] }>(`/api/v1/repositories/${repoId}/refs`),
  createRef: (repoId: string, body: { name: string; oid: string }) =>
    apiFetch<GitRef>(`/api/v1/repositories/${repoId}/refs`, { method: 'POST', body }),
  deleteRef: (repoId: string, body: { name: string; expected_oid: string }) =>
    apiFetch<void>(`/api/v1/repositories/${repoId}/refs`, { method: 'DELETE', body, responseType: 'void' }),
  tree: (repoId: string, ref?: string, path?: string) =>
    apiFetch<TreeListing>(`/api/v1/repositories/${repoId}/tree${buildQuery({ ref, path })}`),
  blob: (repoId: string, oid: string) =>
    apiFetch<BlobContent>(`/api/v1/repositories/${repoId}/blobs/${oid}`),
  commits: (repoId: string, ref?: string, offset = 0, limit = 30) =>
    apiFetch<CommitPage>(`/api/v1/repositories/${repoId}/commits${buildQuery({ ref, offset, limit })}`),
  commitDetail: (repoId: string, oid: string) =>
    apiFetch<CommitDetail>(`/api/v1/repositories/${repoId}/commits/${oid}`),
  diff: (repoId: string, base: string, head: string) =>
    apiFetch<DiffResult>(`/api/v1/repositories/${repoId}/diff${buildQuery({ base, head })}`),
  commitChanges: (
    repoId: string,
    body: { branch: string; expected_head_oid: string | null; message: string; changes: CommitChange[] }
  ) => apiFetch<CommitReceipt>(`/api/v1/repositories/${repoId}/commits`, { method: 'POST', body }),
};

export const knowledgeApi = {
  globalSearch: (q: string, limit = 20) =>
    apiFetch<GlobalKnowledgeSearch>(`/api/v1/knowledge/search${buildQuery({ q, limit })}`),
  tree: (repoId: string, ref?: string) =>
    apiFetch<KnowledgeTree>(`/api/v1/repositories/${repoId}/knowledge/tree${buildQuery({ ref })}`),
  page: (repoId: string, path: string, ref?: string) =>
    apiFetch<KnowledgePage>(`/api/v1/repositories/${repoId}/knowledge/page${buildQuery({ path, ref })}`),
  search: (repoId: string, q: string) =>
    apiFetch<KnowledgeSearch>(`/api/v1/repositories/${repoId}/knowledge/search${buildQuery({ q })}`),
  indexStatus: (repoId: string) =>
    apiFetch<KnowledgeIndexStatus>(`/api/v1/repositories/${repoId}/knowledge/index-status`),
  reindex: (repoId: string) =>
    apiFetch<KnowledgeIndexStatus>(`/api/v1/repositories/${repoId}/knowledge/reindex`, { method: 'POST' }),
  commit: (
    repoId: string,
    body: { branch: string; expected_head_oid: string | null; message: string; changes: CommitChange[] }
  ) => apiFetch<CommitReceipt>(`/api/v1/repositories/${repoId}/knowledge/commits`, { method: 'POST', body }),
};

export interface ResumableUploadProgress {
  pct: number;
  uploadedBytes: number;
  totalBytes: number;
  chunkIndex: number;
  totalChunks: number;
  phase: 'uploading' | 'processing';
  resumed: boolean;
}

const CHUNK_SIZE = 4 * 1024 * 1024; // 4 MiB
const LEGACY_MAX_BYTES = 100 * 1024 * 1024; // 100 MiB

function hex(bytes: Uint8Array): string {
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0')).join('');
}

async function fileFingerprint(file: File): Promise<string> {
  const chunkDigests: Uint8Array[] = [];
  for (let offset = 0; offset < file.size; offset += CHUNK_SIZE) {
    const buffer = await file.slice(offset, Math.min(offset + CHUNK_SIZE, file.size)).arrayBuffer();
    chunkDigests.push(new Uint8Array(await crypto.subtle.digest('SHA-256', buffer)));
  }
  const metadata = new TextEncoder().encode(`${file.name}\0${file.size}\0${file.type}`);
  const combined = new Uint8Array(metadata.length + chunkDigests.length * 32);
  combined.set(metadata);
  chunkDigests.forEach((digest, index) => combined.set(digest, metadata.length + index * 32));
  return hex(new Uint8Array(await crypto.subtle.digest('SHA-256', combined)));
}

export const attachmentsApi = {
  list: (repoId: string, cursor?: string, deleted?: boolean) =>
    apiFetch<Page<Attachment>>(`/api/v1/repositories/${repoId}/attachments${buildQuery({ cursor, deleted: deleted ? 'true' : undefined })}`),
  upload: (
    repoId: string,
    file: File,
    displayName?: string,
    onProgress?: (pct: number, phase: 'uploading' | 'processing') => void,
    signal?: AbortSignal
  ) => {
    const fd = new FormData();
    fd.append('file', file);
    fd.append('kind', 'attachment');
    if (displayName) fd.append('display_name', displayName);
    return uploadWithProgress<Attachment>(`/api/v1/repositories/${repoId}/attachments`, fd, onProgress, signal);
  },
  uploadResumable: async (
    repoId: string,
    file: File,
    displayName: string,
    onProgress?: (state: ResumableUploadProgress) => void,
    signal?: AbortSignal
  ): Promise<Attachment> => {
    if (file.size <= CHUNK_SIZE) {
      return attachmentsApi.upload(repoId, file, displayName, (pct, phase) => {
        onProgress?.({
          pct,
          uploadedBytes: Math.round((pct / 100) * file.size),
          totalBytes: file.size,
          chunkIndex: 1,
          totalChunks: 1,
          phase,
          resumed: false,
        });
      }, signal);
    }

    const contentType = file.type || 'application/octet-stream';
    // Web Crypto is unavailable on plain HTTP private-network origins. Upload
    // still works there, but never resume using an unverified metadata key.
    const fingerprint = globalThis.crypto?.subtle ? await fileFingerprint(file) : null;
    const fpKey = fingerprint ? `hub_upload:${repoId}:${fingerprint}:${displayName}` : null;
    let uploadId = '';
    let offset = 0;
    let resumed = false;

    try {
      const savedId = fpKey ? localStorage.getItem(fpKey) : null;
      if (savedId) {
        const status = await apiFetch<{ upload_id: string; uploaded_bytes: number }>(
          `/api/v1/repositories/${repoId}/attachments/uploads/${savedId}`
        );
        if (status.uploaded_bytes > 0 && status.uploaded_bytes <= file.size) {
          uploadId = savedId;
          offset = status.uploaded_bytes;
          resumed = true;
        }
      }
    } catch {
      // ignore stale session
    }

    if (!uploadId) {
      try {
        const session = await apiFetch<{
          upload_id: string;
          uploaded_bytes: number;
          chunk_size: number;
        }>(`/api/v1/repositories/${repoId}/attachments/uploads`, {
          method: 'POST',
          body: {
            display_name: displayName,
            content_type: contentType,
            total_size: file.size,
          },
        });
        uploadId = session.upload_id;
        offset = session.uploaded_bytes || 0;
        try {
          if (fpKey) localStorage.setItem(fpKey, uploadId);
        } catch {
          // ignore
        }
      } catch (err) {
        if (err instanceof HubApiError && err.status === 404 && file.size <= LEGACY_MAX_BYTES) {
          return attachmentsApi.upload(repoId, file, displayName, (pct, phase) => {
            onProgress?.({
              pct,
              uploadedBytes: Math.round((pct / 100) * file.size),
              totalBytes: file.size,
              chunkIndex: 1,
              totalChunks: 1,
              phase,
              resumed: false,
            });
          }, signal);
        }
        throw err;
      }
    }

    const totalChunks = Math.max(1, Math.ceil(file.size / CHUNK_SIZE));
    const token = getToken();

    while (offset < file.size) {
      if (signal?.aborted) {
        throw new Error('上传已暂停，再次选择同一文件可从当前进度继续');
      }
      const end = Math.min(offset + CHUNK_SIZE, file.size);
      const blob = file.slice(offset, end);
      const chunkIndex = Math.floor(offset / CHUNK_SIZE) + 1;

      let attempt = 0;
      while (true) {
        try {
          const res = await fetch(
            `/api/v1/repositories/${repoId}/attachments/uploads/${uploadId}`,
            {
              method: 'PATCH',
              headers: {
                ...(token ? { Authorization: `Bearer ${token}` } : {}),
                'Content-Type': 'application/octet-stream',
                'X-Upload-Offset': String(offset),
              },
              body: blob,
              signal,
            }
          );
          if (!res.ok) {
            const errJson = await res.json().catch(() => null);
            throw new HubApiError(
              res.status,
              errJson?.error?.code || 'CHUNK_UPLOAD_FAILED',
              errJson?.error?.message || `分片上传失败 (HTTP ${res.status})`
            );
          }
          const data = (await res.json()) as { uploaded_bytes: number };
          offset = data.uploaded_bytes;
          break;
        } catch (err) {
          if (signal?.aborted) {
            throw new Error('上传已暂停，再次选择同一文件可从当前进度继续');
          }
          try {
            const status = await apiFetch<{ uploaded_bytes: number }>(
              `/api/v1/repositories/${repoId}/attachments/uploads/${uploadId}`
            );
            if (status.uploaded_bytes > offset && status.uploaded_bytes <= end) {
              offset = status.uploaded_bytes;
              break;
            }
          } catch {
            // Preserve the original chunk error and retry below.
          }
          attempt += 1;
          if (attempt >= 3) throw err;
          await new Promise((r) => setTimeout(r, 600 * attempt));
        }
      }

      onProgress?.({
        pct: Math.min(99, Math.round((offset / file.size) * 100)),
        uploadedBytes: offset,
        totalBytes: file.size,
        chunkIndex,
        totalChunks,
        phase: 'uploading',
        resumed,
      });
    }

    onProgress?.({
      pct: 100,
      uploadedBytes: file.size,
      totalBytes: file.size,
      chunkIndex: totalChunks,
      totalChunks,
      phase: 'processing',
      resumed,
    });

    const attachment = await apiFetch<Attachment>(
      `/api/v1/repositories/${repoId}/attachments/uploads/${uploadId}/complete`,
      {
        method: 'POST',
        body: {
          display_name: displayName,
          content_type: contentType,
          total_size: file.size,
        },
      }
    );
    try {
      if (fpKey) localStorage.removeItem(fpKey);
    } catch {
      // ignore
    }
    return attachment;
  },
  delete: (attachmentId: string, version: number) =>
    apiFetch<void>(`/api/v1/attachments/${attachmentId}`, { method: 'DELETE', version, responseType: 'void' }),
  restore: (attachmentId: string, version: number) =>
    apiFetch<Attachment>(`/api/v1/attachments/${attachmentId}/restore`, { method: 'POST', version }),
  permanentDelete: (attachmentId: string) =>
    apiFetch<void>(`/api/v1/attachments/${attachmentId}/permanent`, { method: 'DELETE', responseType: 'void' }),
};

export const jobsApi = {
  list: (repoId: string, cursor?: string) =>
    apiFetch<Page<Job>>(`/api/v1/repositories/${repoId}/jobs${buildQuery({ cursor })}`),
  create: (repoId: string, body: { commit_oid: string; pipeline_path?: string }) =>
    apiFetch<Job>(`/api/v1/repositories/${repoId}/jobs`, { method: 'POST', body }),
  get: (jobId: string) => apiFetch<Job>(`/api/v1/jobs/${jobId}`),
  cancel: (jobId: string) => apiFetch<Job>(`/api/v1/jobs/${jobId}/cancel`, { method: 'POST' }),
  logs: (jobId: string, cursor?: string, limit = 200) =>
    apiFetch<Page<JobLog>>(`/api/v1/jobs/${jobId}/logs${buildQuery({ cursor, limit })}`),
  artifacts: (jobId: string, cursor?: string) =>
    apiFetch<Page<JobArtifact>>(`/api/v1/jobs/${jobId}/artifacts${buildQuery({ cursor })}`),
};

export const releasesApi = {
  list: (repoId: string, cursor?: string) =>
    apiFetch<Page<Release>>(`/api/v1/repositories/${repoId}/releases${buildQuery({ cursor })}`),
  create: (repoId: string, body: { build_job_id: string; version_label: string }) =>
    apiFetch<Release>(`/api/v1/repositories/${repoId}/releases`, { method: 'POST', body }),
  get: (releaseId: string) => apiFetch<Release>(`/api/v1/releases/${releaseId}`),
};

export const environmentsApi = {
  list: (projectId: string, cursor?: string, q?: string) =>
    apiFetch<Page<Environment>>(
      `/api/v1/projects/${projectId}/environments${buildQuery({ cursor, q: q?.trim() || undefined })}`
    ),
  create: (
    projectId: string,
    body: {
      slug: string;
      name: string;
      description?: string;
      target_platform?: string;
      target_labels?: Record<string, string>;
    }
  ) => apiFetch<Environment>(`/api/v1/projects/${projectId}/environments`, { method: 'POST', body }),
  get: (envId: string) => apiFetch<Environment>(`/api/v1/environments/${envId}`),
  update: (
    envId: string,
    version: number,
    body: {
      name?: string;
      description?: string;
      target_platform?: string;
      target_labels?: Record<string, string>;
      state?: 'active' | 'blocked';
    }
  ) => apiFetch<Environment>(`/api/v1/environments/${envId}`, { method: 'PATCH', version, body }),
  delete: (envId: string, version: number) =>
    apiFetch<void>(`/api/v1/environments/${envId}`, { method: 'DELETE', version, responseType: 'void' }),
};

export const deploymentsApi = {
  list: (envId: string, cursor?: string) =>
    apiFetch<Page<Deployment>>(`/api/v1/environments/${envId}/deployments${buildQuery({ cursor })}`),
  create: (envId: string, release_id: string) =>
    apiFetch<Deployment>(`/api/v1/environments/${envId}/deployments`, {
      method: 'POST',
      body: { release_id },
    }),
  get: (deploymentId: string) => apiFetch<Deployment>(`/api/v1/deployments/${deploymentId}`),
  cancel: (deploymentId: string, version: number) =>
    apiFetch<Deployment>(`/api/v1/deployments/${deploymentId}/cancel`, { method: 'POST', version }),
  rollback: (deploymentId: string, version: number) =>
    apiFetch<Deployment>(`/api/v1/deployments/${deploymentId}/rollback`, { method: 'POST', version }),
  reconcile: (
    deploymentId: string,
    version: number,
    body: { observed: 'succeeded' | 'failed' | 'rolled_back'; release_id?: string }
  ) =>
    apiFetch<Deployment>(`/api/v1/deployments/${deploymentId}/reconcile`, {
      method: 'POST',
      version,
      body,
    }),
};

export const sshApi = {
  getCa: () => apiFetch<SshCaInfo>('/api/v1/ssh/ca'),
  getConfig: (envId: string) => apiFetch<EnvironmentSshConfig>(`/api/v1/environments/${envId}/ssh`),
  createConfig: (envId: string, body: { host: string; port: number; username: string; enabled: boolean }) =>
    apiFetch<EnvironmentSshConfig>(`/api/v1/environments/${envId}/ssh`, { method: 'POST', body }),
  updateConfig: (
    envId: string,
    version: number,
    body: { host?: string; port?: number; username?: string; enabled?: boolean }
  ) => apiFetch<EnvironmentSshConfig>(`/api/v1/environments/${envId}/ssh`, { method: 'PATCH', version, body }),
  deleteConfig: (envId: string, version: number) =>
    apiFetch<void>(`/api/v1/environments/${envId}/ssh`, { method: 'DELETE', version, responseType: 'void' }),
  listCertificates: (envId: string, cursor?: string) =>
    apiFetch<Page<SshCertificate>>(`/api/v1/environments/${envId}/ssh/certificates${buildQuery({ cursor })}`),
  issueCertificate: (envId: string, body: { public_key: string; ttl_seconds?: number }) =>
    apiFetch<IssuedSshCertificate>(`/api/v1/environments/${envId}/ssh/certificates`, { method: 'POST', body }),
};

export const adminApi = {
  listUsers: (opts?: { cursor?: string; q?: string; includeDeleted?: boolean } | string) => {
    const params =
      typeof opts === 'string'
        ? { cursor: opts }
        : {
            cursor: opts?.cursor,
            q: opts?.q?.trim() || undefined,
            include_deleted: opts?.includeDeleted ? 'true' : undefined,
          };
    return apiFetch<Page<User>>(`/api/v1/users${buildQuery(params)}`);
  },
  createUser: (body: { username: string; password: string; is_admin?: boolean }) =>
    apiFetch<User>('/api/v1/users', { method: 'POST', body }),
  updateUser: (id: string, version: number, body: { username?: string; is_admin?: boolean; active?: boolean }) =>
    apiFetch<User>(`/api/v1/users/${id}`, { method: 'PATCH', version, body }),
  deleteUser: (id: string, version: number) =>
    apiFetch<void>(`/api/v1/users/${id}`, { method: 'DELETE', version, responseType: 'void' }),
  restoreUser: (id: string, version: number) =>
    apiFetch<User>(`/api/v1/users/${id}/restore`, { method: 'POST', version }),
  permanentDeleteUser: (id: string) =>
    apiFetch<void>(`/api/v1/users/${id}/permanent`, { method: 'DELETE', responseType: 'void' }),
  resetUserPassword: (id: string, version: number, password: string) =>
    apiFetch<User>(`/api/v1/users/${id}/password`, { method: 'POST', version, body: { password } }),
  revokeUserSessions: (id: string, version: number) =>
    apiFetch<User>(`/api/v1/users/${id}/sessions/revoke`, { method: 'POST', version }),

  listTeams: (opts?: { cursor?: string; q?: string } | string) => {
    const params =
      typeof opts === 'string'
        ? { cursor: opts }
        : {
            cursor: opts?.cursor,
            q: opts?.q?.trim() || undefined,
          };
    return apiFetch<Page<Team>>(`/api/v1/teams${buildQuery(params)}`);
  },
  createTeam: (body: { name: string; description?: string }) =>
    apiFetch<Team>('/api/v1/teams', { method: 'POST', body }),
  updateTeam: (id: string, version: number, body: { name?: string; description?: string }) =>
    apiFetch<Team>(`/api/v1/teams/${id}`, { method: 'PATCH', version, body }),
  deleteTeam: (id: string, version: number) =>
    apiFetch<void>(`/api/v1/teams/${id}`, { method: 'DELETE', version, responseType: 'void' }),
  listTeamMembers: (teamId: string) =>
    apiFetch<Page<User>>(`/api/v1/teams/${teamId}/members`),
  putTeamMember: (teamId: string, userId: string, version: number) =>
    apiFetch<Team>(`/api/v1/teams/${teamId}/members/${userId}`, { method: 'PUT', version }),
  removeTeamMember: (teamId: string, userId: string, version: number) =>
    apiFetch<Team>(`/api/v1/teams/${teamId}/members/${userId}`, { method: 'DELETE', version }),

  listServiceAccounts: (cursor?: string) =>
    apiFetch<Page<ServiceAccount>>(`/api/v1/service-accounts${buildQuery({ cursor })}`),
  createServiceAccount: (body: { name: string; description?: string }) =>
    apiFetch<ServiceAccount>('/api/v1/service-accounts', { method: 'POST', body }),
  updateServiceAccount: (id: string, version: number, body: { name?: string; description?: string; active?: boolean }) =>
    apiFetch<ServiceAccount>(`/api/v1/service-accounts/${id}`, { method: 'PATCH', version, body }),
  restoreServiceAccount: (id: string, version: number) =>
    apiFetch<ServiceAccount>(`/api/v1/service-accounts/${id}/restore`, { method: 'POST', version }),
  permanentDeleteServiceAccount: (id: string) =>
    apiFetch<void>(`/api/v1/service-accounts/${id}/permanent`, { method: 'DELETE', responseType: 'void' }),
  listAgentTokens: (saId: string, cursor?: string) =>
    apiFetch<Page<AgentToken>>(`/api/v1/service-accounts/${saId}/tokens${buildQuery({ cursor })}`),
  createAgentToken: (
    saId: string,
    body: {
      name: string;
      scopes: AgentScope[];
      project_ids?: string[];
      repository_ids?: string[];
      expires_in_days?: number;
      never_expires?: boolean;
    }
  ) => apiFetch<CreatedAgentToken>(`/api/v1/service-accounts/${saId}/tokens`, { method: 'POST', body }),
  rotateAgentToken: (saId: string, tokenId: string, version: number) =>
    apiFetch<CreatedAgentToken>(`/api/v1/service-accounts/${saId}/tokens/${tokenId}/rotate`, { method: 'POST', version }),
  deleteAgentToken: (saId: string, tokenId: string) =>
    apiFetch<void>(`/api/v1/service-accounts/${saId}/tokens/${tokenId}`, { method: 'DELETE', responseType: 'void' }),

  listRunners: (cursor?: string) => apiFetch<Page<JobRunner>>(`/api/v1/runners${buildQuery({ cursor })}`),
  createRunner: (body: {
    name: string;
    platform?: string;
    labels?: Record<string, string>;
  }) => apiFetch<CreatedJobRunner>('/api/v1/runners', { method: 'POST', body }),
  updateRunner: (
    id: string,
    version: number,
    body: {
      name?: string;
      platform?: string;
      labels?: Record<string, string>;
      max_concurrency?: number;
      status?: 'ready' | 'draining' | 'disabled';
    }
  ) => apiFetch<JobRunner>(`/api/v1/runners/${id}`, { method: 'PATCH', version, body }),
  restoreRunner: (id: string, version: number) =>
    apiFetch<JobRunner>(`/api/v1/runners/${id}/restore`, { method: 'POST', version }),
  permanentDeleteRunner: (id: string) =>
    apiFetch<void>(`/api/v1/runners/${id}/permanent`, { method: 'DELETE', responseType: 'void' }),
  rotateRunnerCredentials: (id: string, version: number) =>
    apiFetch<CreatedJobRunner>(`/api/v1/runners/${id}/credentials/rotate`, { method: 'POST', version }),
  listRunnerAttempts: (id: string, cursor?: string) =>
    apiFetch<Page<JobAttempt>>(`/api/v1/runners/${id}/attempts${buildQuery({ cursor })}`),

  listAudit: (params: {
    actor?: string;
    action?: string;
    outcome?: string;
    target?: string;
    cursor?: string;
    limit?: number;
  }) => apiFetch<Page<AuditEvent>>(`/api/v1/audit${buildQuery(params)}`),
};

export const systemApi = {
  readiness: () => apiFetch<Readiness>('/health/ready', { skipAuth: true }),
  metrics: () => apiFetch<string>('/metrics', { skipAuth: true, responseType: 'text' }),
};
