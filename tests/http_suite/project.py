import concurrent.futures
import urllib.parse


class ProjectTests(object):
    def test_02_ownership_and_duplicate_slug(self):
        project = self.new_project()
        route = "/api/v1/projects/" + project["id"]
        self.request("GET", route, self.alice_token)
        self.request("GET", route, self.admin_token)
        self.request("GET", route, self.bob_token, expected=404)
        self.request("PATCH", route, self.bob_token, {"name": "not allowed"},
                     headers={"If-Match": '"v1"'}, expected=404)
        _, page, _ = self.request("GET", "/api/v1/projects", self.bob_token)
        self.assertNotIn(project["id"], {item["id"] for item in page["items"]})
        self.request("POST", "/api/v1/projects", self.alice_token,
                     {"slug": project["slug"], "name": "duplicate"}, expected=409)

    def test_03_patch_preconditions(self):
        project = self.new_project()
        route = "/api/v1/projects/" + project["id"]
        self.request("PATCH", route, self.alice_token, {"name": "new"}, expected=428)
        for etag in ("v1", '"v0"', '"v01"', '"v1", "v2"', 'W/"v1"', '"v9999999999999999999999"'):
            self.request("PATCH", route, self.alice_token, {"name": "new"},
                         headers={"If-Match": etag}, expected=400)
        _, updated, headers = self.request("PATCH", route, self.alice_token,
                                           {"name": "new", "description": "details"},
                                           headers={"If-Match": '"v1"'})
        self.assertEqual(updated["version"], 2)
        self.assertEqual(updated["description"], "details")
        self.assertEqual(headers["ETag"], '"v2"')
        self.request("PATCH", route, self.alice_token, {"name": "stale"},
                     headers={"If-Match": '"v1"'}, expected=409)
        for body in ({}, {"slug": "renamed"}, {"name": None}, {"name": " "}):
            self.request("PATCH", route, self.alice_token, body,
                         headers={"If-Match": '"v2"'}, expected=400)

    def test_04_concurrent_patch(self):
        project = self.new_project()
        route = "/api/v1/projects/" + project["id"]
        def update(name):
            return self.request("PATCH", route, self.alice_token, {"name": name},
                                headers={"If-Match": '"v1"'}, expected=(200, 409))[0]
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as executor:
            results = list(executor.map(update, ["writer one", "writer two"]))
        self.assertEqual(sorted(results), [200, 409])
        _, current, _ = self.request("GET", route, self.alice_token)
        self.assertEqual(current["version"], 2)

    def test_05_cursor_pagination(self):
        created = {self.new_project()["id"] for _ in range(3)}
        cursor = None
        seen = []
        for _ in range(50):
            path = "/api/v1/projects?limit=1"
            if cursor is not None:
                path += "&cursor=" + urllib.parse.quote(cursor, safe="")
            _, page, _ = self.request("GET", path, self.alice_token)
            self.assertLessEqual(len(page["items"]), 1)
            seen.extend(project["id"] for project in page["items"])
            cursor = page["next_cursor"]
            if cursor is None:
                break
        else:
            self.fail("Pagination never terminated")
        self.assertEqual(len(seen), len(set(seen)))
        self.assertTrue(created.issubset(set(seen)))
        for query in ("limit=0", "limit=201", "limit=no", "limit=", "cursor=", "cursor=bad", "unknown=yes"):
            self.request("GET", "/api/v1/projects?" + query, self.alice_token, expected=400)
