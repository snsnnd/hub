import type { ApiErrorBody } from './types';

const TOKEN_KEY = 'hub_access_token';
let unauthorizedHandler: (() => void) | null = null;

export class HubApiError extends Error {
  status: number;
  code: string;
  requestId?: string;
  details?: Record<string, unknown>;

  constructor(
    status: number,
    code: string,
    message: string,
    requestId?: string,
    details?: Record<string, unknown>
  ) {
    super(message);
    this.name = 'HubApiError';
    this.status = status;
    this.code = code;
    this.requestId = requestId;
    this.details = details;
  }
}

export function setUnauthorizedHandler(handler: (() => void) | null) {
  unauthorizedHandler = handler;
}

export function getToken(): string | null {
  return localStorage.getItem(TOKEN_KEY);
}

export function setToken(token: string | null) {
  if (token) {
    localStorage.setItem(TOKEN_KEY, token);
  } else {
    localStorage.removeItem(TOKEN_KEY);
  }
}

/** Hub backend If-Match format: `"v<version>"` */
export function etag(version: number): string {
  return `"v${version}"`;
}

export function buildQuery(params?: Record<string, string | number | boolean | undefined | null>): string {
  if (!params) return '';
  const sp = new URLSearchParams();
  for (const [k, v] of Object.entries(params)) {
    if (v !== undefined && v !== null && v !== '') {
      sp.set(k, String(v));
    }
  }
  const s = sp.toString();
  return s ? `?${s}` : '';
}

export interface FetchOptions extends Omit<RequestInit, 'body'> {
  body?: unknown;
  version?: number;
  skipAuth?: boolean;
  responseType?: 'json' | 'text' | 'void';
}

export async function apiFetch<T>(path: string, options: FetchOptions = {}): Promise<T> {
  const { body, version, skipAuth, responseType = 'json', headers: customHeaders, ...rest } = options;
  const headers = new Headers(customHeaders);

  if (!skipAuth) {
    const token = getToken();
    if (token) {
      headers.set('Authorization', `Bearer ${token}`);
    }
  }

  if (version !== undefined) {
    headers.set('If-Match', etag(version));
  }

  let serializedBody: BodyInit | undefined;
  if (body !== undefined) {
    if (body instanceof FormData) {
      serializedBody = body;
    } else {
      headers.set('Content-Type', 'application/json');
      serializedBody = JSON.stringify(body);
    }
  }

  const res = await fetch(path, {
    ...rest,
    headers,
    body: serializedBody,
  });

  if (!res.ok) {
    let code = `HTTP_${res.status}`;
    let message = res.statusText || '请求失败';
    let requestId = res.headers.get('X-Request-Id') || undefined;
    let details: Record<string, unknown> | undefined;

    try {
      const data = (await res.json()) as Partial<ApiErrorBody>;
      if (data?.error) {
        code = data.error.code || code;
        message = data.error.message || message;
        requestId = data.error.request_id || requestId;
        details = data.error.details;
      }
    } catch {
      // Ignore non-JSON error body
    }

    if (res.status === 401 && !skipAuth && unauthorizedHandler) {
      unauthorizedHandler();
    }

    throw new HubApiError(res.status, code, message, requestId, details);
  }

  if (res.status === 204 || responseType === 'void') {
    return undefined as T;
  }
  if (responseType === 'text') {
    return (await res.text()) as T;
  }
  return (await res.json()) as T;
}

export function uploadWithProgress<T>(
  path: string,
  formData: FormData,
  onProgress?: (percent: number, phase: 'uploading' | 'processing') => void,
  signal?: AbortSignal
): Promise<T> {
  return new Promise((resolve, reject) => {
    if (signal?.aborted) {
      reject(new Error('上传已暂停'));
      return;
    }
    const xhr = new XMLHttpRequest();
    xhr.open('POST', path, true);
    const token = getToken();
    if (token) {
      xhr.setRequestHeader('Authorization', `Bearer ${token}`);
    }

    xhr.upload.onprogress = (ev) => {
      if (ev.lengthComputable && onProgress) {
        const pct = Math.min(100, Math.round((ev.loaded / ev.total) * 100));
        onProgress(pct, pct >= 100 ? 'processing' : 'uploading');
      }
    };

    xhr.onload = () => {
      if (xhr.status >= 200 && xhr.status < 300) {
        try {
          resolve(JSON.parse(xhr.responseText) as T);
        } catch {
          reject(new HubApiError(xhr.status, 'PARSE_ERROR', '响应解析失败'));
        }
      } else {
        let code = `HTTP_${xhr.status}`;
        let message = xhr.statusText || '上传失败';
        let requestId: string | undefined;
        try {
          const data = JSON.parse(xhr.responseText) as Partial<ApiErrorBody>;
          if (data?.error) {
            code = data.error.code || code;
            message = data.error.message || message;
            requestId = data.error.request_id;
          }
        } catch {
          // ignore
        }
        if (xhr.status === 401 && unauthorizedHandler) {
          unauthorizedHandler();
        }
        reject(new HubApiError(xhr.status, code, message, requestId));
      }
    };

    xhr.onerror = () => {
      reject(new HubApiError(0, 'NETWORK_ERROR', '网络异常，上传中断'));
    };

    const abort = () => xhr.abort();
    xhr.onabort = () => reject(new Error('上传已暂停'));
    xhr.onloadend = () => signal?.removeEventListener('abort', abort);
    signal?.addEventListener('abort', abort, { once: true });
    xhr.send(formData);
  });
}

export async function downloadAuthorizedFile(url: string, filename: string) {
  const headers = new Headers();
  const token = getToken();
  if (token) {
    headers.set('Authorization', `Bearer ${token}`);
  }
  const res = await fetch(url, { headers });
  if (!res.ok) {
    throw new HubApiError(res.status, `HTTP_${res.status}`, '下载文件失败');
  }
  const blob = await res.blob();
  const objUrl = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = objUrl;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  URL.revokeObjectURL(objUrl);
}
