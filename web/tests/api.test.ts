import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { adminApi, attachmentsApi, deploymentsApi, environmentsApi, projectsApi, reposApi } from '../src/api/endpoints';
import { apiFetch, setToken, setUnauthorizedHandler, uploadWithProgress } from '../src/api/client';

const store = new Map<string, string>();
const json = (body: unknown, status = 200) => new Response(JSON.stringify(body), {
  status, headers: { 'Content-Type': 'application/json' },
});

beforeEach(() => {
  store.clear();
  vi.stubGlobal('localStorage', {
    getItem: (key: string) => store.get(key) ?? null,
    setItem: (key: string, value: string) => store.set(key, value),
    removeItem: (key: string) => store.delete(key),
  });
  vi.stubGlobal('fetch', vi.fn(async () => json({})));
  setToken('test-session');
});

afterEach(() => {
  setUnauthorizedHandler(null);
  vi.unstubAllGlobals();
});

describe('versioned mutation contracts', () => {
  it.each([
    ['cancel deployment', () => deploymentsApi.cancel('deployment', 7), '/api/v1/deployments/deployment/cancel'],
    ['rollback deployment', () => deploymentsApi.rollback('deployment', 7), '/api/v1/deployments/deployment/rollback'],
    ['reconcile deployment', () => deploymentsApi.reconcile('deployment', 7, { observed: 'failed' }), '/api/v1/deployments/deployment/reconcile'],
    ['reset password', () => adminApi.resetUserPassword('user', 7, 'test-password'), '/api/v1/users/user/password'],
    ['revoke sessions', () => adminApi.revokeUserSessions('user', 7), '/api/v1/users/user/sessions/revoke'],
    ['add team member', () => adminApi.putTeamMember('team', 'user', 7), '/api/v1/teams/team/members/user'],
    ['remove team member', () => adminApi.removeTeamMember('team', 'user', 7), '/api/v1/teams/team/members/user'],
    ['rotate agent token', () => adminApi.rotateAgentToken('account', 'token', 7), '/api/v1/service-accounts/account/tokens/token/rotate'],
    ['rotate runner credential', () => adminApi.rotateRunnerCredentials('runner', 7), '/api/v1/runners/runner/credentials/rotate'],
  ])('%s includes If-Match', async (_name, call, path) => {
    await call();
    const [actual, options] = vi.mocked(fetch).mock.calls[0];
    expect(actual).toBe(path);
    const headers = new Headers(options?.headers);
    expect(headers.get('If-Match')).toBe('"v7"');
    expect(headers.get('Authorization')).toBe('Bearer test-session');
  });

  it('creates ordinary users without unsupported fields', async () => {
    await adminApi.createUser({ username: 'alice', password: 'test-password' });
    const options = vi.mocked(fetch).mock.calls[0][1];
    expect(JSON.parse(String(options?.body))).toEqual({ username: 'alice', password: 'test-password' });
  });

  it('sends label dictionaries for runner/environment creation', async () => {
    const labels = { tier: 'prod', arch: 'amd64' };
    await adminApi.createRunner({ name: 'runner', labels });
    await environmentsApi.create('project', { name: 'Production', slug: 'prod', target_labels: labels });
    expect(JSON.parse(String(vi.mocked(fetch).mock.calls[0][1]?.body)).labels).toEqual(labels);
    expect(JSON.parse(String(vi.mocked(fetch).mock.calls[0][1]?.body))).not.toHaveProperty('max_concurrency');
    expect(JSON.parse(String(vi.mocked(fetch).mock.calls[1][1]?.body)).target_labels).toEqual(labels);
  });

  it('clears sessions through the unauthorized handler', async () => {
    const unauthorized = vi.fn();
    setUnauthorizedHandler(unauthorized);
    vi.mocked(fetch).mockResolvedValueOnce(json({ error: { code: 'UNAUTHENTICATED', message: 'Expired' } }, 401));
    await expect(apiFetch('/api/v1/me')).rejects.toMatchObject({ status: 401, code: 'UNAUTHENTICATED' });
    expect(unauthorized).toHaveBeenCalledOnce();
  });
});

describe('cursor pagination requests', () => {
  it('passes the project cursor and server-side search query', async () => {
    await projectsApi.list('project-cursor', 50, ' backend ');
    expect(vi.mocked(fetch).mock.calls[0][0]).toBe(
      '/api/v1/projects?cursor=project-cursor&limit=50&q=backend'
    );
  });

  it('passes the repository cursor for active and deleted pages', async () => {
    await reposApi.list('project', 'repo-cursor', true);
    expect(vi.mocked(fetch).mock.calls[0][0]).toBe(
      '/api/v1/projects/project/repositories?cursor=repo-cursor&deleted=true'
    );
  });
});

describe('resumable upload content identity', () => {
  const size = 4 * 1024 * 1024 + 32;

  it('does not reuse a session for different bytes with identical file metadata', async () => {
    const first = new File([new Uint8Array(size).fill(65)], 'build.bin', { lastModified: 100 });
    const second = new File([new Uint8Array(size).fill(66)], 'build.bin', { lastModified: 100 });
    const controller = new AbortController();
    let sessions = 0;
    vi.mocked(fetch).mockImplementation(async (_path, options) => {
      if (options?.method === 'POST') {
        sessions += 1;
        controller.abort();
        return json({ upload_id: `session-${sessions}`, uploaded_bytes: 0, chunk_size: 4194304 });
      }
      throw new Error('No old session should be queried');
    });
    await expect(attachmentsApi.uploadResumable('repo', first, first.name, undefined, controller.signal)).rejects.toThrow('暂停');
    await expect(attachmentsApi.uploadResumable('repo', second, second.name, undefined, controller.signal)).rejects.toThrow('暂停');
    expect(sessions).toBe(2);
    expect([...store.keys()].filter((key) => key.startsWith('hub_upload:'))).toHaveLength(2);
  });

  it('queries the committed offset after a lost chunk response', async () => {
    const file = new File([new Uint8Array(size)], 'build.bin');
    let offset = 0;
    let patches = 0;
    vi.mocked(fetch).mockImplementation(async (path, options) => {
      if (String(path).endsWith('/complete')) return json({ id: 'attachment' });
      if (options?.method === 'POST') return json({ upload_id: 'session', uploaded_bytes: 0, chunk_size: 4194304 });
      if (options?.method === 'PATCH') {
        expect(new Headers(options.headers).get('X-Upload-Offset')).toBe(String(offset));
        offset += (options.body as Blob).size;
        patches += 1;
        if (patches === 1) throw new TypeError('Response lost');
        return json({ uploaded_bytes: offset });
      }
      return json({ uploaded_bytes: offset });
    });
    await expect(attachmentsApi.uploadResumable('repo', file, file.name)).resolves.toEqual({ id: 'attachment' });
    expect(patches).toBe(2);
    expect(offset).toBe(size);
    expect([...store.keys()].filter((key) => key.startsWith('hub_upload:'))).toHaveLength(0);
  });

  it('still uploads without Web Crypto, without trusting stored filename-based sessions', async () => {
    vi.stubGlobal('crypto', {});
    const file = new File([new Uint8Array(size)], 'build.bin');
    let offset = 0;
    vi.mocked(fetch).mockImplementation(async (path, options) => {
      if (String(path).endsWith('/complete')) return json({ id: 'attachment' });
      if (options?.method === 'POST') return json({ upload_id: 'fresh', uploaded_bytes: 0, chunk_size: 4194304 });
      offset += (options?.body as Blob).size;
      return json({ uploaded_bytes: offset });
    });
    await expect(attachmentsApi.uploadResumable('repo', file, file.name)).resolves.toEqual({ id: 'attachment' });
    expect([...store.keys()].filter((key) => key.startsWith('hub_upload:'))).toHaveLength(0);
  });

  it('honors an already aborted small-file upload without opening XHR', async () => {
    const controller = new AbortController();
    controller.abort();
    await expect(uploadWithProgress('/upload', new FormData(), undefined, controller.signal)).rejects.toThrow('暂停');
  });
});
