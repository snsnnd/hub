import os
import subprocess


class GitClient(object):
    @classmethod
    def git_url(cls, repository_id, token):
        return "http://hub:" + token + "@127.0.0.1:" + str(cls.port) + "/git/" + repository_id + ".git"

    def git(self, *arguments, cwd=None, check=True, timeout=180):
        environment = dict(os.environ)
        environment.update({
            "GIT_TERMINAL_PROMPT": "0",
            "GIT_CONFIG_NOSYSTEM": "1",
            "HOME": str(self.root / "home"),
            "GIT_AUTHOR_NAME": "Hub Test",
            "GIT_AUTHOR_EMAIL": "hub@example.test",
            "GIT_COMMITTER_NAME": "Hub Test",
            "GIT_COMMITTER_EMAIL": "hub@example.test",
        })
        result = subprocess.run(["git", *arguments], cwd=cwd, env=environment, text=True,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
        if check and result.returncode != 0:
            raise AssertionError("git " + " ".join(arguments) + " failed:\n" + result.stderr)
        return result
