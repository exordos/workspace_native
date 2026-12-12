"""Guard the idempotent publish step of linux-release.yml (issue #1534).

History this harness pins down:
- 0.62.1 / 0.85.0: a manually created GitHub Release survived until the tag
  job's publish step, where `gh release create` hard-failed "release with the
  same tag name already exists" although publication had succeeded. The step
  became idempotent: a pre-existing release is verified (tag target equals
  this run's sha, both required assets present) and only its notes are synced.
- Round 1, exordy HIGH: the tag target must be resolved through the git
  commits API (`gh api repos/<repo>/commits/<tag>`, which peels annotated
  tags); `gh release view --json` has no `targetCommitOid` field, so the old
  check silently failed and always fell through to the create path.
- Round 2, coderabbit major: same unsupported-field defect class, line-level
  cite. Guarded mechanically: the extracted step must never mention
  `targetCommitOid` again.
- Round 2, exordy medium: a commits API failure (rate limit, permissions)
  must surface its own error and must not be reported as an unresolvable
  tag, and no lookup failure may masquerade as "release missing" (which
  would hit the create path).
- Round 2, coderabbit minor: persist this mock-`gh` harness as the
  regression coverage the workflow change lacked.

The harness extracts the real `Verify the Linux assets and publish` run
script from the workflow YAML and executes it in a sandbox against a mock
`gh` driven by a scenario dict, so the assertions run against the exact
shell logic CI executes.
"""

import hashlib
import json
import os
import pathlib
import subprocess
import tempfile
import unittest

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[3]
LINUX_WORKFLOW = ROOT / ".github" / "workflows" / "linux-release.yml"

VERSION = "0.99.0"
GITHUB_SHA = "1" * 40
OTHER_SHA = "2" * 40
LINUX_ASSET = f"Exordos-Workspace-Native-{VERSION}-linux-x86_64.tar.gz"
PUBLISH_STEP_NAME = "Verify the Linux assets and publish"

MOCK_GH = r"""#!/usr/bin/env python3
import json
import os
import sys

scenario = json.loads(open(os.environ["MOCK_GH_SCENARIO"]).read())
argv = sys.argv[1:]

with open(os.environ["MOCK_GH_LOG"], "a") as log:
    log.write(json.dumps(argv) + "\n")


def emit_error(spec):
    sys.stderr.write(spec["stderr"] + "\n")
    sys.exit(spec["rc"])


if argv[:2] == ["release", "view"]:
    if "--json" in argv and argv[argv.index("--json") + 1] == "assets":
        # The mock applies the caller's jq filter here: one asset name per
        # line, which is what `.assets[].name` yields under the real gh.
        for name in scenario.get("assets", []):
            print(name)
        sys.exit(0)
    if "release_view_error" in scenario:
        emit_error(scenario["release_view_error"])
    if scenario.get("release_exists"):
        print(json.dumps({"tagName": argv[1]}))
        sys.exit(0)
    emit_error({"rc": 1, "stderr": "gh: Not Found (HTTP 404)"})
elif argv[:1] == ["api"]:
    if "commits_api_error" in scenario:
        emit_error(scenario["commits_api_error"])
    tag_sha = scenario.get("tag_sha")
    if tag_sha is None:
        emit_error({"rc": 1, "stderr": "gh: Not Found (HTTP 404)"})
    print(tag_sha)  # the mock resolves `--jq .sha` on the caller's behalf
elif argv[:2] in (["release", "edit"], ["release", "create"]):
    sys.exit(0)
else:
    sys.stderr.write("mock gh: unexpected invocation %r\n" % (argv,))
    sys.exit(99)
"""

FAKE_RELEASE_NOTES = """#!/usr/bin/env python3
import argparse
import pathlib

parser = argparse.ArgumentParser()
parser.add_argument("--version", required=True)
parser.add_argument("--out", required=True)
args = parser.parse_args()
pathlib.Path(args.out).write_text("# Release %s\\n\\nHarness notes.\\n" % args.version)
"""


def publish_step_script():
    workflow = yaml.safe_load(LINUX_WORKFLOW.read_text(encoding="utf-8"))
    steps = workflow["jobs"]["publish-release"]["steps"]
    for step in steps:
        if step.get("name") == PUBLISH_STEP_NAME:
            run_script = step.get("run")
            assert run_script, "publish step has no run script"
            return run_script
    raise AssertionError("publish-release step %r not found" % PUBLISH_STEP_NAME)


class ReleasePublishHarnessTest(unittest.TestCase):
    def setUp(self):
        self.script = publish_step_script()

    def run_publish(self, scenario):
        """Run the extracted publish script against the mock gh."""
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "assets" / "linux").mkdir(parents=True)
            payload = root / "assets" / "linux" / LINUX_ASSET
            payload.write_bytes(b"release-payload")
            digest = hashlib.sha256(payload.read_bytes()).hexdigest()
            (root / "assets" / "linux" / "SHA256SUMS").write_text(
                "%s  %s\n" % (digest, LINUX_ASSET)
            )
            scripts = root / "packages" / "native" / "scripts"
            scripts.mkdir(parents=True)
            (scripts / "release-notes.py").write_text(FAKE_RELEASE_NOTES)
            bin_dir = root / "bin"
            bin_dir.mkdir()
            mock = bin_dir / "gh"
            mock.write_text(MOCK_GH)
            mock.chmod(0o755)
            scenario_file = root / "scenario.json"
            scenario_file.write_text(json.dumps(scenario))
            log_file = root / "gh-calls.log"
            log_file.touch()
            env = dict(os.environ)
            env.update(
                PATH="%s%s%s" % (bin_dir, os.pathsep, env["PATH"]),
                GITHUB_REF_NAME=VERSION,
                GITHUB_SHA=GITHUB_SHA,
                GITHUB_REPOSITORY="exordos/workspace_native",
                MOCK_GH_SCENARIO=str(scenario_file),
                MOCK_GH_LOG=str(log_file),
            )
            proc = subprocess.run(
                ["bash", "-c", self.script],
                cwd=root,
                env=env,
                capture_output=True,
                text=True,
            )
            calls = [json.loads(line) for line in log_file.read_text().splitlines()]
        return proc, calls

    @staticmethod
    def calls_of(calls, *prefix):
        return [c for c in calls if c[: len(prefix)] == list(prefix)]

    def test_valid_reuse_syncs_notes_without_create(self):
        # Annotated and lightweight tags both peel to a commit sha through
        # the commits API, so the step verdict must be identical for both;
        # the tag shape lives on the server side of `gh api commits/<tag>`.
        for tag_shape in ("annotated", "lightweight"):
            with self.subTest(tag_shape=tag_shape):
                proc, calls = self.run_publish(
                    {
                        "release_exists": True,
                        "tag_sha": GITHUB_SHA,
                        "assets": [LINUX_ASSET, "SHA256SUMS"],
                    }
                )
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertIn("syncing notes", proc.stdout)
                self.assertEqual(len(self.calls_of(calls, "release", "edit")), 1)
                self.assertEqual(self.calls_of(calls, "release", "create"), [])

    def test_tag_target_mismatch_fails(self):
        proc, calls = self.run_publish(
            {
                "release_exists": True,
                "tag_sha": OTHER_SHA,
                "assets": [LINUX_ASSET, "SHA256SUMS"],
            }
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("targets %s" % OTHER_SHA, proc.stderr)
        self.assertIn("expected %s" % GITHUB_SHA, proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "create"), [])
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_missing_asset_is_named(self):
        proc, calls = self.run_publish(
            {"release_exists": True, "tag_sha": GITHUB_SHA, "assets": [LINUX_ASSET]}
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("missing required asset SHA256SUMS", proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_missing_release_takes_create_path_with_verify_tag(self):
        proc, calls = self.run_publish(
            {
                "release_exists": False,
                "release_view_error": {
                    "rc": 1,
                    "stderr": "gh: Not Found (HTTP 404)",
                },
            }
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        creates = self.calls_of(calls, "release", "create")
        self.assertEqual(len(creates), 1)
        self.assertIn("--verify-tag", creates[0])
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_commits_api_failure_surfaces_as_api_error(self):
        # exordy medium: a rate limit on the commits API must blame the API,
        # never the tag, and must not fall through to create.
        proc, calls = self.run_publish(
            {
                "release_exists": True,
                "commits_api_error": {
                    "rc": 1,
                    "stderr": "gh: API rate limit exceeded for user (HTTP 403)",
                },
                "assets": [LINUX_ASSET, "SHA256SUMS"],
            }
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("commits API failed", proc.stderr)
        self.assertIn("rate limit", proc.stderr)
        self.assertNotIn("does not resolve to a commit", proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "create"), [])
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_release_lookup_failure_does_not_fall_through_to_create(self):
        # A non-404 release lookup failure must abort with the preserved API
        # error; treating it as "missing" would re-create an existing release.
        proc, calls = self.run_publish(
            {
                "release_view_error": {
                    "rc": 1,
                    "stderr": "gh: Internal Server Error (HTTP 500)",
                }
            }
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("Release lookup for %s failed" % VERSION, proc.stderr)
        self.assertIn("HTTP 500", proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "create"), [])

    def test_step_never_uses_unsupported_target_commit_field(self):
        # coderabbit major: gh release view has no targetCommitOid; a
        # regression to it must be caught by this file. The step keeps an
        # explanatory comment naming the absent field, so only code lines
        # are scanned.
        code = "\n".join(
            line
            for line in self.script.splitlines()
            if not line.strip().startswith("#")
        )
        self.assertNotIn("targetCommitOid", code)
        self.assertIn("repos/$GITHUB_REPOSITORY/commits/$version", code)


if __name__ == "__main__":
    unittest.main()
