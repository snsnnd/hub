import argparse
import pathlib
import sys
import unittest


# CTest invokes this script with python -I, which excludes the script directory.
# Add only this source-controlled directory, never the caller's working directory.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

from http_suite.agent import AgentTokenTests
from http_suite.attachment import AttachmentTests
from http_suite.deployment import DeploymentTests
from http_suite.fixture import HttpFixture
from http_suite.identity_access import IdentityAccessTests
from http_suite.jobs import JobTests
from http_suite.knowledge import KnowledgeTests
from http_suite.observability import ObservabilityTests
from http_suite.project import ProjectTests
from http_suite.repository import RepositoryTests
from http_suite.ssh import SshTests
from http_suite.transport import TransportTests


class HttpE2E(IdentityAccessTests, ProjectTests, TransportTests, RepositoryTests,
              KnowledgeTests, AttachmentTests, ObservabilityTests, AgentTokenTests, JobTests,
              DeploymentTests, SshTests, HttpFixture):
    """One shared fixture, with the original numbered test order across domains."""


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--server", required=True, type=pathlib.Path)
    parser.add_argument("--admin", required=True, type=pathlib.Path)
    parser.add_argument("--runner", type=pathlib.Path)
    parser.add_argument("--spec", required=True, type=pathlib.Path)
    options = parser.parse_args()
    options.server = options.server.resolve(strict=True)
    options.admin = options.admin.resolve(strict=True)
    if options.runner is not None:
        options.runner = options.runner.resolve(strict=True)
    options.spec = options.spec.resolve(strict=True)
    HttpE2E.options = options
    suite = unittest.defaultTestLoader.loadTestsFromTestCase(HttpE2E)
    result = unittest.TextTestRunner(verbosity=2).run(suite)
    if not result.wasSuccessful() and HttpE2E.saved_logs:
        print("Server output:\n" + HttpE2E.saved_logs, file=sys.stderr)
    return 0 if result.wasSuccessful() else 1



if __name__ == "__main__":
    raise SystemExit(main())
