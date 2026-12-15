import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import spec from '../../api/openapi.json';
import { adminApi, deploymentsApi, environmentsApi, jobsApi, projectsApi, releasesApi, reposApi, sshApi } from '../src/api/endpoints';

// Check the serialized JSON against the source-controlled API, not a second
// handwritten copy of its allowed/required field list.
const resolve = (schema: any): any => schema?.$ref
  ? resolve(schema.$ref.slice(2).split('/').reduce((value: any, key: string) => value[key], spec))
  : schema;

function validate(value: any, unresolved: any) {
  const schema = resolve(unresolved);
  if (!schema) return;
  if (value === null && schema.nullable) return;
  for (const part of schema.allOf ?? []) validate(value, part);
  if (schema.enum) expect(schema.enum).toContain(value);
  if (schema.type === 'object') {
    expect(value).not.toBeNull();
    expect(Array.isArray(value)).toBe(false);
    expect(typeof value).toBe('object');
    for (const key of schema.required ?? []) expect(value).toHaveProperty(key);
    for (const [key, child] of Object.entries(value)) {
      if (schema.additionalProperties === false) expect(schema.properties ?? {}).toHaveProperty(key);
      validate(child, schema.properties?.[key] ?? (typeof schema.additionalProperties === 'object' ? schema.additionalProperties : undefined));
    }
  } else if (schema.type === 'array') {
    expect(Array.isArray(value)).toBe(true);
    value.forEach((child: any) => validate(child, schema.items));
  } else if (schema.type === 'integer') {
    expect(Number.isSafeInteger(value)).toBe(true);
  } else if (schema.type) {
    expect(typeof value).toBe(schema.type);
  }
}

beforeEach(() => {
  vi.stubGlobal('localStorage', { getItem: () => null });
  vi.stubGlobal('fetch', vi.fn(async (path: string, options: RequestInit) => {
    const entry = Object.entries(spec.paths).find(([template]) =>
      new RegExp(`^${template.replace(/\{[^}]+\}/g, '[^/]+')}$`).test(path));
    expect(entry, `Missing OpenAPI path: ${path}`).toBeDefined();
    const pathItem: any = entry![1];
    const operation = pathItem[options.method!.toLowerCase()];
    expect(operation).toBeDefined();
    for (const unresolved of [...(pathItem.parameters ?? []), ...(operation.parameters ?? [])]) {
      const parameter = resolve(unresolved);
      if (parameter.in === 'header' && parameter.required) {
        expect(new Headers(options.headers).has(parameter.name)).toBe(true);
      }
    }
    const body = resolve(operation.requestBody);
    if (body?.required) expect(options.body).toBeDefined();
    if (options.body) {
      validate(JSON.parse(String(options.body)), body?.content?.['application/json']?.schema);
    }
    return new Response('{}', { status: 200 });
  }));
});

afterEach(() => vi.unstubAllGlobals());

it.each([
  ['user creation', () => adminApi.createUser({ username: 'alice', password: 'test-password' })],
  ['user update', () => adminApi.updateUser('user', 1, { active: false })],
  ['team creation', () => adminApi.createTeam({ name: 'Team', description: '' })],
  ['team membership', () => adminApi.putTeamMember('team', 'user', 1)],
  ['runner creation', () => adminApi.createRunner({ name: 'Runner', labels: { tier: 'build' } })],
  ['runner update', () => adminApi.updateRunner('runner', 1, { max_concurrency: 2, status: 'draining' })],
  ['agent token creation', () => adminApi.createAgentToken('account', { name: 'Agent', scopes: ['attachment.write'], repository_ids: ['repo'], expires_in_days: 1 })],
  ['project creation', () => projectsApi.create({ slug: 'project', name: 'Project', description: '' })],
  ['repository creation', () => reposApi.create('project', { slug: 'repo', name: 'Repository' })],
  ['Git ref creation', () => reposApi.createRef('repo', { name: 'refs/heads/topic', oid: 'a'.repeat(40) })],
  ['Git ref deletion', () => reposApi.deleteRef('repo', { name: 'refs/heads/topic', expected_oid: 'a'.repeat(40) })],
  ['environment creation', () => environmentsApi.create('project', { slug: 'prod', name: 'Production', target_labels: { tier: 'prod' } })],
  ['deployment creation', () => deploymentsApi.create('environment', 'release')],
  ['deployment reconciliation', () => deploymentsApi.reconcile('deployment', 1, { observed: 'failed' })],
  ['build creation', () => jobsApi.create('repo', { commit_oid: 'a'.repeat(40) })],
  ['release creation', () => releasesApi.create('repo', { build_job_id: 'job', version_label: 'v1' })],
  ['SSH config creation', () => sshApi.createConfig('environment', { host: '127.0.0.1', port: 22, username: 'deploy', enabled: true })],
])('%s matches the OpenAPI request contract', async (_name, call) => {
  await call();
  expect(fetch).toHaveBeenCalledOnce();
});
