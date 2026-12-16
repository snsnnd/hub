export interface ApiErrorBody {
  error: {
    code: string;
    message: string;
    request_id: string;
    details?: Record<string, unknown>;
  };
}

export interface Page<T> {
  items: T[];
  next_cursor: string | null;
}

export interface PlatformActor {
  kind: 'user' | 'service_account' | 'system';
  id: string;
}

export interface User {
  id: string;
  username: string;
  is_admin: boolean;
  active: boolean;
  deleted: boolean;
  version: number;
  created_at: string;
}

export interface LoginResponse {
  access_token: string;
  token_type: string;
  expires_at: string;
  user: User;
}

export interface Team {
  id: string;
  name: string;
  description: string;
  version: number;
  created_at: string;
}

export interface TeamMember {
  user_id: string;
  username?: string;
  role: 'owner' | 'member';
  created_at?: string;
}

export interface Project {
  id: string;
  slug: string;
  name: string;
  description: string;
  state: string;
  version: number;
  created_at: string;
}

export interface Capabilities {
  actions: string[];
}

export type ProjectRole = 'owner' | 'maintainer' | 'developer' | 'reporter' | 'viewer';

export interface Grant {
  id: string;
  subject_type: 'user' | 'team' | 'service_account';
  subject_id: string;
  resource_type: 'project';
  resource_id: string;
  role: ProjectRole;
  version: number;
  created_at: string;
}

export interface Repository {
  id: string;
  project_id: string;
  slug: string;
  name: string;
  description: string;
  default_branch: string;
  object_format: string;
  state: 'ready' | 'reconciling' | 'archived' | 'deleted';
  version: number;
  created_by: string;
  created_at: string;
  clone_url: string;
}

export interface GitRef {
  name: string;
  type: 'branch' | 'tag';
  oid: string;
}

export interface GitCommit {
  oid: string;
  parents: string[];
  author_name: string;
  author_email: string;
  authored_at: string;
  committer_name: string;
  committer_email: string;
  committed_at: string;
  subject: string;
}

export interface CommitStats {
  files_changed: number;
  insertions: number;
  deletions: number;
}

export interface GitFileChange {
  path: string;
  old_path?: string | null;
  status: string;
  insertions: number;
  deletions: number;
  binary: boolean;
}

export interface CommitDetail extends GitCommit {
  message: string;
  stats?: CommitStats;
  files?: GitFileChange[];
}

export interface CommitPage {
  items: GitCommit[];
  next_offset: number | null;
}

export interface TreeEntry {
  name: string;
  path: string;
  type: 'blob' | 'tree';
  mode: string;
  oid: string;
  size: number | null;
}

export interface TreeListing {
  ref: string;
  oid: string;
  path: string;
  items: TreeEntry[];
  truncated: boolean;
}

export interface BlobContent {
  oid: string;
  size: number;
  encoding: string;
  content: string;
}

export interface DiffResult {
  base: { ref: string; oid: string };
  head: { ref: string; oid: string };
  stats: CommitStats;
  files: GitFileChange[];
  patch: string;
}

export interface CommitChange {
  op: 'upsert' | 'delete' | 'rename';
  path: string;
  from?: string;
  text?: string;
  content_base64?: string;
}

export interface CommitReceipt {
  operation_id: string;
  commit_oid: string;
  head_oid: string;
}

export interface KnowledgeItem {
  path: string;
  name: string;
  type: 'file' | 'directory' | 'blob' | 'tree';
  size?: number | null;
}

export interface KnowledgeTree {
  ref: string;
  resolved_oid: string | null;
  root: string;
  items: KnowledgeItem[];
  truncated: boolean;
}

export interface KnowledgePage {
  ref: string;
  source_oid: string;
  path: string;
  title: string;
  blob_oid: string;
  size: number;
  content: string;
}

export interface KnowledgeHit {
  path: string;
  title: string;
  snippet: string;
  score: number;
  source_oid: string;
}

export interface KnowledgeSearch {
  query: string;
  status: string;
  indexed_oid: string | null;
  hits: KnowledgeHit[];
}

export interface GlobalKnowledgeHit {
  repository_id: string;
  project_id: string;
  repository_slug: string;
  repository_name: string;
  path: string;
  title: string;
  snippet: string;
  score: number;
  source_oid: string;
  blob_oid: string;
}

export interface GlobalKnowledgeSearch {
  query: string;
  limit: number;
  hits: GlobalKnowledgeHit[];
}

export interface KnowledgeIndexStatus {
  status: string;
  indexed_oid: string | null;
  current_oid: string | null;
  root: string;
  page_count: number;
  indexed_at: string | null;
  last_error: string | null;
}

export interface Attachment {
  id: string;
  repository_id: string;
  kind: 'attachment';
  display_name: string;
  content_type: string;
  size: number;
  sha256: string;
  state: string;
  creator_id: string;
  creator?: PlatformActor;
  created_at: string;
  version: number;
  download_url: string;
}

export interface Job {
  id: string;
  kind: 'build' | 'deploy';
  repository_id: string;
  actor_id: string;
  actor?: PlatformActor;
  commit_oid: string;
  pipeline_path: string;
  state: 'queued' | 'claimed' | 'running' | 'succeeded' | 'failed' | 'canceled' | 'cancelled';
  attempt: number;
  max_attempts: number;
  cancel_requested: boolean;
  error_code: string | null;
  error_message: string | null;
  created_at: string;
  started_at: string | null;
  finished_at: string | null;
}

export interface JobLog {
  sequence: number;
  stream: string;
  text: string;
  created_at: string;
}

export interface JobArtifact {
  id: string;
  job_id: string;
  attempt_id: string;
  name: string;
  size: number;
  sha256: string;
  created_at: string;
  download_url: string;
}

export interface ReleaseArtifact {
  artifact_id: string;
  name: string;
  size: number;
  sha256: string;
}

export interface Release {
  id: string;
  repository_id: string;
  commit_oid: string;
  build_job_id: string;
  version_label: string;
  state: 'published' | 'revoked';
  artifacts: ReleaseArtifact[];
  manifest?: unknown;
  created_by: PlatformActor;
  created_by_id: string;
  created_at: string;
}

export interface Environment {
  id: string;
  project_id: string;
  slug: string;
  name: string;
  description: string;
  state: 'active' | 'blocked' | 'unknown';
  version: number;
  target_platform: string | null;
  target_labels: Record<string, string>;
  current_release_id: string | null;
  previous_release_id: string | null;
  created_by: PlatformActor;
  created_by_id: string;
  created_at: string;
}

export interface DeploymentEvent {
  sequence: number;
  type: string;
  message: string;
  created_at: string;
}

export interface Deployment {
  id: string;
  environment_id: string;
  release_id: string;
  previous_release_id: string | null;
  action: 'deploy' | 'rollback';
  state: 'queued' | 'claimed' | 'running' | 'succeeded' | 'failed' | 'canceled' | 'unknown';
  job_id: string | null;
  requested_by: PlatformActor;
  requested_by_id: string;
  error_code: string | null;
  error_message: string | null;
  version: number;
  created_at: string;
  started_at: string | null;
  finished_at: string | null;
  events: DeploymentEvent[];
}

export interface EnvironmentSshConfig {
  environment_id: string;
  enabled: boolean;
  host: string;
  port: number;
  username: string;
  version: number;
  updated_by: PlatformActor;
  updated_by_id: string;
  created_at: string;
  updated_at: string;
}

export interface SshCertificate {
  id: string;
  environment_id: string;
  serial: number;
  key_id: string;
  principal: string;
  public_key_fingerprint: string;
  valid_after: string;
  valid_before: string;
  issued_by: PlatformActor;
  issued_by_id: string;
  created_at: string;
}

export interface IssuedSshCertificate extends SshCertificate {
  certificate: string;
  ca_public_key: string;
  host: string;
  port: number;
  username: string;
  ttl_seconds: number;
  expires_at: string;
}

export interface SshCaInfo {
  public_key: string;
  fingerprint: string;
  created_at: string;
}

export type AgentScope =
  | 'project.read'
  | 'repository.read'
  | 'repository.write'
  | 'repository.refs.manage'
  | 'job.read'
  | 'job.run'
  | 'job.cancel'
  | 'artifact.read'
  | 'attachment.read'
  | 'attachment.write';

export interface ServiceAccount {
  id: string;
  name: string;
  description: string;
  active: boolean;
  created_at: string;
  version: number;
}

export interface AgentToken {
  id: string;
  service_account_id: string;
  name: string;
  scopes: AgentScope[];
  project_ids: string[];
  repository_ids: string[];
  expires_at: string | null;
  revoked_at: string | null;
  created_at: string;
}

export interface CreatedAgentToken extends AgentToken {
  access_token: string;
  token_type: string;
}

export interface JobRunner {
  id: string;
  name: string;
  status: 'ready' | 'draining' | 'disabled';
  platform: string | null;
  labels: Record<string, string>;
  max_concurrency: number;
  version: number;
  last_seen_at: string | null;
  created_at: string;
}

export interface CreatedJobRunner extends JobRunner {
  access_token: string;
  token_type: string;
}

export interface JobAttempt {
  id: string;
  job_id: string;
  runner_id: string;
  attempt_no: number;
  state: string;
  fencing_token: number;
  leased_at: string;
  lease_expires_at: string;
  last_heartbeat_at: string | null;
  started_at: string | null;
  finished_at?: string | null;
}

export interface AuditEvent {
  sequence: number;
  id: string;
  request_id: string;
  actor_id: string;
  action: string;
  outcome: 'success' | 'denied' | 'failure';
  target: string;
  occurred_at: string;
}

export interface Readiness {
  status: string;
  database: boolean | string;
  fts5: boolean | string;
  initialized: boolean | string;
  git: boolean | string;
}
