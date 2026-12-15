import json
import urllib.error
import urllib.request
import uuid

from .schema import SchemaAssertions


class HttpClient(SchemaAssertions):
    @classmethod
    def request(cls, method, path, token=None, body=None, expected=200,
                headers=None, raw=None, declared=True):
        request_headers = dict(headers or {})
        if token is not None:
            request_headers["Authorization"] = "Bearer " + token
        if raw is not None:
            data = raw
        elif body is not None:
            data = json.dumps(body, ensure_ascii=False).encode("utf-8")
            request_headers.setdefault("Content-Type", "application/json")
        else:
            data = None
        request = urllib.request.Request(cls.base_url + path, data=data,
                                         headers=request_headers, method=method)
        try:
            response = urllib.request.urlopen(request, timeout=15)
        except urllib.error.HTTPError as error:
            response = error
        with response:
            status = response.status
            output_headers = response.headers
            content = response.read()
        allowed = expected if isinstance(expected, (tuple, list, set)) else [expected]
        if status not in allowed:
            raise AssertionError(f"{method} {path}: expected {allowed}, got {status}: {content!r}")
        request_id = output_headers.get("X-Request-Id")
        if not request_id:
            raise AssertionError("Response lacks X-Request-Id")
        uuid.UUID(request_id)
        if status == 204:
            if content:
                raise AssertionError("204 response has a body")
            payload = None
        else:
            if "application/json" not in output_headers.get("Content-Type", ""):
                raise AssertionError("Response is not JSON: " + repr(content))
            payload = json.loads(content)
            if status >= 400 and "error" in payload:
                if payload["error"]["request_id"] != request_id:
                    raise AssertionError("Error and header request IDs differ")
        if declared:
            operation = cls.operation(method, path)
            schema_response = cls.resolve(operation["responses"].get(str(status), operation["responses"].get("default", {})))
            for name, header in schema_response.get("headers", {}).items():
                actual = output_headers.get(name)
                if actual is None:
                    raise AssertionError("Declared response header is absent: " + name)
                cls.validate_schema(actual, cls.resolve(header)["schema"])
            content_spec = schema_response.get("content", {})
            if content_spec:
                cls.validate_schema(payload, content_spec["application/json"]["schema"])
        return status, payload, output_headers

    @classmethod
    def login(cls, username, password=None):
        _, response, _ = cls.request("POST", "/api/v1/auth/login",
                                     body={"username": username, "password": password or cls.password})
        return response["access_token"]

    @staticmethod
    def multipart_body(boundary, fields, files):
        chunks = []
        for name, value in fields:
            chunks.append(("--" + boundary).encode())
            chunks.append(('Content-Disposition: form-data; name="%s"' % name).encode("utf-8"))
            chunks.append(b"")
            chunks.append(value.encode("utf-8"))
        for name, filename, content_type, data in files:
            chunks.append(("--" + boundary).encode())
            chunks.append(('Content-Disposition: form-data; name="%s"; filename="%s"'
                           % (name, filename)).encode("utf-8"))
            if content_type is not None:
                chunks.append(("Content-Type: " + content_type).encode())
            chunks.append(b"")
            chunks.append(data)
        chunks.append(("--" + boundary + "--\r\n").encode())
        return b"\r\n".join(chunks)
