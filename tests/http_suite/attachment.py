import hashlib
import sqlite3
import urllib.request
import uuid


class AttachmentTests(object):
    def test_18_chunked_attachments(self):
        project = self.new_project()
        repositories = "/api/v1/projects/" + project["id"] + "/repositories"
        _, repo, _ = self.request("POST", repositories, self.alice_token,
                                  {"slug": "chunks-" + uuid.uuid4().hex[:12], "name": "Chunks"}, expected=201)
        _, sibling, _ = self.request("POST", repositories, self.alice_token,
                                     {"slug": "sibling-" + uuid.uuid4().hex[:12], "name": "Sibling"}, expected=201)
        base = "/api/v1/repositories/" + repo["id"] + "/attachments/uploads"
        # Exercise the 4 MiB client chunk size, beyond the ordinary JSON body limit.
        content = bytes(range(256)) * (16 * 1024) + b"chunked-upload-tail"
        metadata = {"display_name": "chunked.bin", "content_type": "application/octet-stream",
                    "total_size": len(content)}
        _, session, _ = self.request("POST", base, self.alice_token, metadata, expected=201)
        route = base + "/" + session["upload_id"]
        self.assertEqual(session["uploaded_bytes"], 0)
        self.assertEqual(session["chunk_size"], 4 * 1024 * 1024)
        self.request("GET", route, self.bob_token, expected=404)
        self.request("GET", route, self.admin_token, expected=404)
        foreign = "/api/v1/repositories/" + sibling["id"] + "/attachments/uploads/" + session["upload_id"]
        self.request("PATCH", foreign, self.alice_token, raw=b"x",
                     headers={"X-Upload-Offset": "0"}, expected=404)
        self.request("PATCH", base + "/" + str(uuid.uuid4()), self.alice_token, raw=b"x",
                     headers={"X-Upload-Offset": "0"}, expected=404)
        for offset in ("-1", "0junk", "+0", "9223372036854775808"):
            self.request("PATCH", route, self.alice_token, raw=b"x",
                         headers={"X-Upload-Offset": offset}, expected=400)
        split = 4 * 1024 * 1024
        _, progress, _ = self.request("PATCH", route, self.alice_token, raw=content[:split],
                                      headers={"Content-Type": "application/octet-stream",
                                               "X-Upload-Offset": "0"})
        self.assertEqual(progress["uploaded_bytes"], split)
        self.request("PATCH", route, self.alice_token, raw=b"conflicting bytes",
                     headers={"X-Upload-Offset": "0"}, expected=409)
        _, progress, _ = self.request("GET", route, self.alice_token)
        self.assertEqual(progress["uploaded_bytes"], split)
        self.request("POST", route + "/complete", self.alice_token, metadata, expected=409)
        self.request("PATCH", route, self.alice_token, raw=content[split:] + b"overflow",
                     headers={"X-Upload-Offset": str(split)}, expected=413)
        self.request("PATCH", route, self.alice_token, raw=content[split:],
                     headers={"X-Upload-Offset": str(split)})
        self.request("POST", route + "/complete", self.alice_token,
                     dict(metadata, display_name="changed.bin"), expected=409)
        _, attachment, _ = self.request("POST", route + "/complete", self.alice_token, metadata, expected=201)
        self.assertEqual(attachment["size"], len(content))
        self.assertEqual(attachment["sha256"], hashlib.sha256(content).hexdigest())
        request = urllib.request.Request(self.base_url + attachment["download_url"],
                                         headers={"Authorization": "Bearer " + self.alice_token})
        with urllib.request.urlopen(request, timeout=15) as response:
            self.assertEqual(response.read(), content)
        self.request("GET", route, self.alice_token, expected=404)
        self.request("POST", route + "/complete", self.alice_token, metadata, expected=404)
        self.request("POST", base, self.alice_token, dict(metadata, total_size=536870913), expected=413)
        empty_metadata = dict(metadata, display_name="empty.bin", total_size=0)
        _, empty_session, _ = self.request("POST", base, self.alice_token, empty_metadata, expected=201)
        _, empty, _ = self.request("POST", base + "/" + empty_session["upload_id"] + "/complete",
                                   self.alice_token, empty_metadata, expected=201)
        self.assertEqual(empty["size"], 0)
        self.assertEqual(empty["sha256"], hashlib.sha256(b"").hexdigest())

    def test_18_agent_attachments(self):
        project = self.new_project()
        other_project = self.new_project()

        def repository(owner):
            _, result, _ = self.request(
                "POST", "/api/v1/projects/" + owner["id"] + "/repositories", self.alice_token,
                {"slug": "attachments-" + uuid.uuid4().hex[:12], "name": "Agent attachments"},
                expected=201)
            return result

        repo, sibling, other = repository(project), repository(project), repository(other_project)
        route = "/api/v1/repositories/" + repo["id"] + "/attachments"
        _, account, _ = self.request("POST", "/api/v1/service-accounts", self.admin_token,
                                      {"name": "attachments-" + uuid.uuid4().hex[:12]}, expected=201)
        grants = "/api/v1/projects/" + project["id"] + "/grants"

        def grant(role):
            return self.request("POST", grants, self.alice_token,
                                {"subject_type": "service_account", "subject_id": account["id"],
                                 "role": role}, expected=201)[1]

        current_grant = grant("developer")
        tokens = "/api/v1/service-accounts/" + account["id"] + "/tokens"
        secrets = []

        def issue(scopes, repositories=None, projects=None, expected=201):
            _, result, _ = self.request("POST", tokens, self.admin_token,
                                         {"name": "attachments", "scopes": scopes,
                                          "repository_ids": repositories or [],
                                          "project_ids": projects or [], "expires_in_days": 1},
                                         expected=expected)
            if expected == 201:
                secrets.append(result["access_token"])
            return result

        reader = issue(["attachment.read"], [repo["id"]])["access_token"]
        writer = issue(["attachment.write"], [repo["id"]], [project["id"]])["access_token"]
        both = issue(["attachment.read", "attachment.write"], [repo["id"]])
        chunk_base = route + "/uploads"
        chunk_metadata = {"display_name": "agent-chunk.txt", "content_type": "text/plain", "total_size": 3}
        self.request("POST", chunk_base, reader, chunk_metadata, expected=404)
        _, chunk_session, _ = self.request("POST", chunk_base, writer, chunk_metadata, expected=201)
        chunk_route = chunk_base + "/" + chunk_session["upload_id"]
        self.request("GET", chunk_route, reader, expected=404)
        self.request("PATCH", chunk_route, writer, raw=b"abc", headers={"X-Upload-Offset": "0"})
        _, chunk_attachment, _ = self.request("POST", chunk_route + "/complete", writer, chunk_metadata, expected=201)
        self.assertEqual(chunk_attachment["creator"], {"kind": "service_account", "id": account["id"]})
        # Keep the existing list-pagination assertions independent of the chunk regression.
        self.request("DELETE", "/api/v1/attachments/" + chunk_attachment["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        project_reader = issue(["attachment.read"], projects=[project["id"]])["access_token"]
        legacy = issue(["repository.read", "repository.write"], [repo["id"]])["access_token"]
        issue(["attachment.write"], projects=[project["id"]], expected=400)
        boundary = "attachments" + uuid.uuid4().hex
        content = ("attachment-secret-" + uuid.uuid4().hex).encode() + bytes(range(256))
        upload_headers = {"Content-Type": "multipart/form-data; boundary=" + boundary}
        body = self.multipart_body(boundary, [], [("file", "agent.bin", "application/octet-stream", content)])

        def upload(token, target=repo, raw=body, expected=201):
            return self.request("POST", "/api/v1/repositories/" + target["id"] + "/attachments",
                                token, raw=raw, headers=upload_headers, expected=expected)[1]

        human_attachment = upload(self.alice_token)
        self.assertEqual(human_attachment["creator"]["kind"], "user")
        self.assertEqual(human_attachment["creator"]["id"], human_attachment["creator_id"])
        attachment = upload(writer)
        self.assertEqual(attachment["creator"], {"kind": "service_account", "id": account["id"]})
        self.assertEqual(attachment["creator_id"], "service_account:" + account["id"])
        self.assertEqual(attachment["sha256"], hashlib.sha256(content).hexdigest())
        sibling_attachment, other_attachment = upload(self.alice_token, sibling), upload(self.alice_token, other)
        attachment_route = "/api/v1/attachments/" + attachment["id"]
        self.request("GET", attachment_route, reader)
        request = urllib.request.Request(self.base_url + attachment["download_url"],
                                         headers={"Authorization": "Bearer " + reader})
        with urllib.request.urlopen(request, timeout=15) as response:
            self.assertEqual(response.read(), content)
            self.assertEqual(response.headers["Cache-Control"], "no-store")
        upload(reader, expected=404)
        self.request("GET", attachment_route, writer, expected=404)
        self.request("GET", attachment["download_url"], writer, expected=404)
        self.request("GET", route, writer, expected=404)

        def denied(token, target=repo, item=attachment, expected=404):
            upload(token, target, expected=expected)
            self.request("GET", "/api/v1/repositories/" + target["id"] + "/attachments?limit=1",
                         token, expected=expected)
            self.request("GET", "/api/v1/attachments/" + item["id"], token, expected=expected)
            self.request("GET", item["download_url"], token, expected=expected)

        denied(legacy)
        denied(both["access_token"], sibling, sibling_attachment)
        denied(both["access_token"], other, other_attachment)
        self.request("GET", "/api/v1/attachments/" + sibling_attachment["id"], project_reader)
        self.request("GET", "/api/v1/attachments/" + other_attachment["id"], project_reader, expected=404)
        self.request("DELETE", attachment_route, both["access_token"],
                     headers={"If-Match": '\"v1\"'}, expected=403)
        for field in ("creator", "creator_id", "actor", "requested_by_user_id"):
            forged = self.multipart_body(boundary, [(field, account["id"])],
                                          [("file", "forged", "text/plain", b"x")])
            upload(writer, raw=forged, expected=400)

        items = [human_attachment, attachment] + [upload(writer) for _ in range(3)]
        expected_ids = sorted(item["id"] for item in items)
        seen, cursor = [], None
        while True:
            path = route + "?limit=2" + ("&cursor=" + cursor if cursor else "")
            _, page, _ = self.request("GET", path, reader)
            seen.extend(item["id"] for item in page["items"])
            self.assertTrue(all(item["repository_id"] == repo["id"] for item in page["items"]))
            cursor = page["next_cursor"]
            if cursor is None:
                break
        self.assertEqual(seen, expected_ids)
        _, first, _ = self.request("GET", route + "?limit=1", reader)
        first_id = first["items"][0]["id"]
        self.request("DELETE", "/api/v1/attachments/" + first_id, self.alice_token,
                     headers={"If-Match": '\"v1\"'}, expected=204)
        _, remaining, _ = self.request("GET", route + "?limit=200", reader)
        self.assertEqual([item["id"] for item in remaining["items"]], expected_ids[1:])
        self.assertTrue(all(item["state"] == "ready" for item in remaining["items"]))
        self.request("GET", "/api/v1/attachments/" + first_id, reader, expected=404)
        self.request("GET", "/api/v1/attachments/" + first_id + "/content", reader, expected=404)
        _, page, _ = self.request("GET", route + "?limit=1&cursor=" + first["next_cursor"], reader)
        self.assertEqual(page["items"][0]["id"], expected_ids[1])
        _, page, _ = self.request("GET", route + "?cursor=" + sibling_attachment["id"], reader)
        self.assertEqual([item["id"] for item in page["items"]],
                         [value for value in expected_ids if value != first_id and value > sibling_attachment["id"]])
        _, page, _ = self.request("GET", route + "?cursor=ffffffff-ffff-ffff-ffff-ffffffffffff", reader)
        self.assertEqual(page, {"items": [], "next_cursor": None})
        for query in ("limit=0", "limit=201", "limit=x", "cursor=", "cursor=invalid", "unknown=1"):
            self.request("GET", route + "?" + query, reader, expected=400)
        self.request("GET", route, self.bob_token, expected=404)
        empty_body = self.multipart_body(boundary, [], [("file", "empty", "text/plain", b"")])
        live = upload(writer, raw=empty_body)
        self.assertEqual(live["size"], 0)
        self.assertEqual(live["creator"]["kind"], "service_account")

        def remove_grant(value):
            self.request("DELETE", "/api/v1/grants/" + value["id"], self.alice_token,
                         headers={"If-Match": '\"v1\"'}, expected=204)

        remove_grant(current_grant)
        current_grant = grant("viewer")
        self.request("GET", "/api/v1/attachments/" + live["id"], reader)
        upload(writer, expected=404)
        issue(["attachment.write"], [repo["id"]], expected=400)
        remove_grant(current_grant)
        denied(both["access_token"], item=live)
        grant("maintainer")
        upload(writer)
        self.request("DELETE", tokens + "/" + both["id"], self.admin_token, expected=204)
        denied(both["access_token"], item=live, expected=401)
        expiring = issue(["attachment.read", "attachment.write"], [repo["id"]])
        with sqlite3.connect(str(self.data_dir / "db" / "hub.db")) as database:
            database.execute("UPDATE iam_agent_tokens SET expires_at=1 WHERE id=?", (expiring["id"],))
        denied(expiring["access_token"], item=live, expected=401)
        repo_route = "/api/v1/repositories/" + repo["id"]
        self.request("POST", repo_route + "/archive", self.alice_token,
                     headers={"If-Match": '\"v1\"'}, expected=200)
        self.request("GET", "/api/v1/attachments/" + live["id"], reader)
        upload(writer, expected=409)
        self.request("POST", repo_route + "/restore", self.alice_token,
                     headers={"If-Match": '\"v2\"'}, expected=200)
        self.request("DELETE", repo_route, self.alice_token,
                     headers={"If-Match": '\"v3\"'}, expected=204)
        denied(reader, item=live)
        self.assertNotIn(content[:50].decode("ascii"), self.logs())
        for secret in secrets:
            self.assertNotIn(secret, self.logs())

    def test_18_attachments(self):
        project = self.new_project()
        repositories = "/api/v1/projects/" + project["id"] + "/repositories"
        slug = "attach-" + uuid.uuid4().hex[:12]
        _, repo, _ = self.request("POST", repositories, self.alice_token,
                                  {"slug": slug, "name": "Attachments"}, expected=201)
        upload_route = "/api/v1/repositories/" + repo["id"] + "/attachments"
        content = "附件正文\n".encode("utf-8") + bytes(range(256))
        boundary = "hubtest" + uuid.uuid4().hex

        body = self.multipart_body(
            boundary,
            [("display_name", "设计稿 2026.txt")],
            [("file", "设计稿.txt", "text/plain", content)])
        _, attachment, headers = self.request(
            "POST", upload_route, self.alice_token, raw=body,
            headers={"Content-Type": "multipart/form-data; boundary=" + boundary}, expected=201)
        self.assertEqual(attachment["display_name"], "设计稿 2026.txt")
        self.assertEqual(attachment["content_type"], "text/plain")
        self.assertEqual(attachment["size"], len(content))
        self.assertEqual(attachment["sha256"], hashlib.sha256(content).hexdigest())
        self.assertEqual(attachment["state"], "ready")
        self.assertEqual(headers["Location"], "/api/v1/attachments/" + attachment["id"])
        self.assertEqual(attachment["download_url"],
                         "/api/v1/attachments/" + attachment["id"] + "/content")

        attachment_route = "/api/v1/attachments/" + attachment["id"]
        _, meta, meta_headers = self.request("GET", attachment_route, self.alice_token)
        self.assertEqual(meta["id"], attachment["id"])
        self.assertEqual(meta_headers["ETag"], '"v1"')

        request = urllib.request.Request(
            self.base_url + attachment["download_url"],
            headers={"Authorization": "Bearer " + self.alice_token, "Range": "bytes=0-3"})
        with urllib.request.urlopen(request, timeout=15) as response:
            self.assertEqual(response.status, 200)
            self.assertEqual(response.read(), content)
            self.assertEqual(response.headers["Content-Type"], "text/plain")
            disposition = response.headers["Content-Disposition"]
            self.assertIn("attachment;", disposition)
            self.assertIn("filename*=UTF-8''", disposition)

        self.request("GET", attachment_route, self.bob_token, expected=404)
        self.request("GET", attachment["download_url"], self.bob_token, expected=404)
        self.request("POST", upload_route, self.alice_token, raw=b"raw",
                     headers={"Content-Type": "application/octet-stream"}, expected=415)
        missing = self.multipart_body(boundary, [("display_name", "x.txt")], [])
        self.request("POST", upload_route, self.alice_token, raw=missing,
                     headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                     expected=400)
        duplicate = self.multipart_body(
            boundary,
            [("display_name", "a.txt"), ("display_name", "b.txt")],
            [("file", "a.txt", "text/plain", b"a")])
        self.request("POST", upload_route, self.alice_token, raw=duplicate,
                     headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                     expected=400)
        both = self.multipart_body(
            boundary, [],
            [("file", "a.txt", "text/plain", b"a"), ("file", "b.txt", "text/plain", b"b")])
        self.request("POST", upload_route, self.alice_token, raw=both,
                     headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                     expected=400)
        unknown = self.multipart_body(
            boundary, [("folder", "x")], [("file", "a.txt", "text/plain", b"a")])
        self.request("POST", upload_route, self.alice_token, raw=unknown,
                     headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                     expected=400)
        self.request("POST", upload_route, self.bob_token, raw=body,
                     headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                     expected=404)

        self.request("DELETE", attachment_route, self.alice_token, expected=428)
        self.request("DELETE", attachment_route, self.alice_token,
                     headers={"If-Match": '"v2"'}, expected=409)
        self.request("DELETE", attachment_route, self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        self.request("GET", attachment_route, self.alice_token, expected=404)
        self.request("DELETE", attachment_route, self.alice_token,
                     headers={"If-Match": '"v2"'}, expected=404)

        second_body = self.multipart_body(
            boundary, [], [("file", "binary.bin", "application/octet-stream", b"\x00\x01\x02")])
        _, second, _ = self.request(
            "POST", upload_route, self.alice_token, raw=second_body,
            headers={"Content-Type": "multipart/form-data; boundary=" + boundary}, expected=201)
        self.request("DELETE", "/api/v1/repositories/" + repo["id"], self.alice_token,
                     headers={"If-Match": '"v1"'}, expected=204)
        self.request("GET", "/api/v1/attachments/" + second["id"], self.alice_token, expected=404)
        self.request("GET", second["download_url"], self.alice_token, expected=404)
        self.request("POST", upload_route, self.alice_token, raw=second_body,
                     headers={"Content-Type": "multipart/form-data; boundary=" + boundary},
                     expected=404)
