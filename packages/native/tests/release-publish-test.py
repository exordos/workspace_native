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
- Round 3, exordy medium (finding 1): syncing notes on reuse must not erase
  a maintainer's edits or the macOS-assets status note. The generated block
  is marker-delimited and only the inside of that block is replaced; a body
  without the markers is preserved untouched.
- Round 3, exordy medium (finding 2): a verified DRAFT release must not stay
  green while remaining unpublished; the step publishes the draft only after
  every verification passed.
- Round 3, exordy mediums (findings 3+4): asset-name presence alone can
  accept a release carrying different Linux artifacts; the step downloads
  the published assets and proves their bytes and checksum digest equal the
  gated build of this run before accepting reuse.
- Round 3, coderabbit minor: existence is classified by the REST status code
  of `gh api repos/<repo>/releases/tags/<tag>`, never by `gh release view`
  error text, so a transient lookup failure can never route to create.

The harness extracts the real `Verify the Linux assets and publish` run
script from the workflow YAML and executes it in a sandbox against a mock
`gh` driven by a scenario dict, so the assertions run against the exact
shell logic CI executes.
"""

import hashlib
import importlib.util
import json
import os
import pathlib
import subprocess
import tempfile
import unittest

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[3]
LINUX_WORKFLOW = ROOT / ".github" / "workflows" / "linux-release.yml"
SYNC_SCRIPT = ROOT / "packages" / "native" / "scripts" / "release-body-sync.py"

VERSION = "0.99.0"
GITHUB_SHA = "1" * 40
OTHER_SHA = "2" * 40
LINUX_ASSET = f"Exordos-Workspace-Native-{VERSION}-linux-x86_64.tar.gz"
PUBLISH_STEP_NAME = "Verify the Linux assets and publish"
BUILD_BYTES = b"release-payload"
BUILD_DIGEST = hashlib.sha256(BUILD_BYTES).hexdigest()

# Same markers the create/reuse paths publish (kept in sync by
# test_generated_markers_match_the_sync_script below).
GEN_START = "<!-- workspace-native-generated-notes:start -->"
GEN_END = "<!-- workspace-native-generated-notes:end -->"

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


def capture_notes():
    capture = os.environ.get("MOCK_GH_CAPTURE")
    if not capture or "--notes-file" not in argv:
        return
    path = argv[argv.index("--notes-file") + 1]
    with open(capture, "a") as fh:
        fh.write(json.dumps({"argv": argv,
                             "notes": open(path).read()}) + "\n")


if argv[:2] == ["release", "view"]:
    # Legacy transitional branch: kept so scenarios can still drive the
    # old lookup shape; the round-3 step must not call `gh release view`.
    if "--json" in argv and argv[argv.index("--json") + 1] == "assets":
        for name in scenario.get("assets", []):
            print(name)
        sys.exit(0)
    if "release_view_error" in scenario:
        emit_error(scenario["release_view_error"])
    if scenario.get("release_exists"):
        print(json.dumps({"tagName": argv[1]}))
        sys.exit(0)
    emit_error({"rc": 1, "stderr": "gh: Not Found (HTTP 404)"})
elif argv[:2] == ["release", "download"]:
    if "published_assets" not in scenario:
        emit_error({"rc": 1, "stderr": "mock gh: no published_assets in scenario"})
    dest = argv[argv.index("--dest") + 1]
    for name, content in scenario["published_assets"].items():
        with open(os.path.join(dest, name), "w") as fh:
            fh.write(content)
    marker = os.environ.get("MOCK_GH_DOWNLOADED")
    if marker:
        open(marker, "a").close()
elif argv[:2] in (["release", "edit"], ["release", "create"]):
    capture_notes()
    if argv[:2] == ["release", "edit"]:
        # The edit mutates the server state so later lookups observe it,
        # exactly like GitHub replacing the release body.
        state_path = os.environ.get("MOCK_GH_STATE")
        if state_path:
            base_body = scenario.get("body", "")
            marker = os.environ.get("MOCK_GH_DOWNLOADED")
            if marker and os.path.exists(marker) and "body_late" in scenario:
                base_body = scenario["body_late"]
            state = {
                "body": base_body,
                "draft": bool(
                    scenario.get("draft_late", scenario.get("draft", False))
                ),
            }
            if os.path.exists(state_path):
                with open(state_path) as fh:
                    state = json.load(fh)
            if "--notes-file" in argv:
                with open(argv[argv.index("--notes-file") + 1]) as fh:
                    state["body"] = fh.read()
            if "--draft=false" in argv:
                state["draft"] = False
            with open(state_path, "w") as fh:
                json.dump(state, fh)
    sys.exit(0)
elif argv[:1] == ["api"]:
    path = argv[1] if len(argv) > 1 else ""
    if "/releases/tags/" in path:
        if "release_lookup_error" in scenario:
            emit_error(scenario["release_lookup_error"])
        if not scenario.get("release_exists"):
            emit_error({"rc": 1, "stderr": "gh: Not Found (HTTP 404)"})
        # Server state, once created by a `release edit`, carries exactly
        # what the last write stored, so read-backs see our own write.
        # A maintainer edit landing after the first write is modelled by
        # conflict_body (lands once) or conflict_body_always (lands again
        # after every write); landing it OVERWRITES the server state, which
        # is what a concurrent edit physically does.
        state_path = os.environ.get("MOCK_GH_STATE")
        state = None
        if state_path and os.path.exists(state_path):
            with open(state_path) as fh:
                state = json.load(fh)
        # coderabbit round 6 witness: edit_after_reads/edit_body model a
        # maintainer edit that lands AFTER workflow read #N and BEFORE its
        # write: it mutates server state exactly once and is then silently
        # overwritten by any blind write (GitHub has no conditional write
        # for release bodies), so only a pre-write re-read can observe it.
        if "edit_after_reads" in scenario:
            counter = os.environ.get("MOCK_GH_GETCOUNT")
            try:
                n_read = int(open(counter).read()) if counter and os.path.exists(counter) else 0
            except ValueError:
                n_read = 0
            n_read += 1
            if counter:
                with open(counter, "w") as fh:
                    fh.write(str(n_read))
            if n_read == int(scenario["edit_after_reads"]) + 1 and state is None:
                state = {
                    "body": scenario["edit_body"],
                    "draft": bool(scenario.get("draft", False)),
                }
                if state_path:
                    with open(state_path, "w") as fh:
                        json.dump(state, fh)
        if state is not None:
            body, draft = state["body"], state["draft"]
            lands = scenario.get("conflict_body_always") or (
                scenario.get("conflict_body")
                and not state.get("conflict_served")
            )
            if lands:
                body = (
                    scenario.get("conflict_body")
                    or scenario.get("conflict_body_always")
                )
                state["body"] = body
                state["conflict_served"] = True
                with open(state_path, "w") as fh:
                    json.dump(state, fh)
        else:
            draft = bool(scenario.get("draft", False))
            body = scenario.get("body", "")
            # Race witness: a maintainer edit landing while the assets
            # download is in flight must be visible to the
            # post-verification re-lookup.
            marker = os.environ.get("MOCK_GH_DOWNLOADED")
            if marker and os.path.exists(marker) and "body_late" in scenario:
                body = scenario["body_late"]
                draft = bool(
                    scenario.get("draft_late", scenario.get("draft", False))
                )
        release = {
            "draft": draft,
            "assets": [{"name": name} for name in scenario.get("assets", [])],
            "body": body,
        }
        print(json.dumps(release))
    else:
        # commits probe: `gh api repos/<repo>/commits/<tag> --jq .sha`
        if "commits_api_error" in scenario:
            emit_error(scenario["commits_api_error"])
        tag_sha = scenario.get("tag_sha")
        if tag_sha is None:
            emit_error({"rc": 1, "stderr": "gh: Not Found (HTTP 404)"})
        print(tag_sha)  # the mock resolves `--jq .sha` on the caller's behalf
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


def load_sync_module():
    spec = importlib.util.spec_from_file_location("release_body_sync", SYNC_SCRIPT)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def published_matching():
    """The published assets identical to the gated build the harness stages."""
    return {
        LINUX_ASSET: BUILD_BYTES.decode(),
        "SHA256SUMS": "%s  %s\n" % (BUILD_DIGEST, LINUX_ASSET),
    }


def reuse_scenario(**overrides):
    scenario = {
        "release_exists": True,
        "tag_sha": GITHUB_SHA,
        "assets": [LINUX_ASSET, "SHA256SUMS"],
        "published_assets": published_matching(),
    }
    scenario.update(overrides)
    return scenario


class ReleasePublishHarnessTest(unittest.TestCase):
    def setUp(self):
        self.script = publish_step_script()

    def run_publish(self, scenario):
        """Run the extracted publish script against the mock gh."""
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            (root / "assets" / "linux").mkdir(parents=True)
            payload = root / "assets" / "linux" / LINUX_ASSET
            payload.write_bytes(BUILD_BYTES)
            (root / "assets" / "linux" / "SHA256SUMS").write_text(
                "%s  %s\n" % (BUILD_DIGEST, LINUX_ASSET)
            )
            scripts = root / "packages" / "native" / "scripts"
            scripts.mkdir(parents=True)
            (scripts / "release-notes.py").write_text(FAKE_RELEASE_NOTES)
            if SYNC_SCRIPT.exists():
                (scripts / "release-body-sync.py").write_text(
                    SYNC_SCRIPT.read_text()
                )
            bin_dir = root / "bin"
            bin_dir.mkdir()
            mock = bin_dir / "gh"
            mock.write_text(MOCK_GH)
            mock.chmod(0o755)
            scenario_file = root / "scenario.json"
            scenario_file.write_text(json.dumps(scenario))
            log_file = root / "gh-calls.log"
            log_file.touch()
            capture_file = root / "gh-capture.log"
            capture_file.touch()
            env = dict(os.environ)
            env.update(
                PATH="%s%s%s" % (bin_dir, os.pathsep, env["PATH"]),
                GITHUB_REF_NAME=VERSION,
                GITHUB_SHA=GITHUB_SHA,
                GITHUB_REPOSITORY="exordos/workspace_native",
                MOCK_GH_SCENARIO=str(scenario_file),
                MOCK_GH_LOG=str(log_file),
                MOCK_GH_CAPTURE=str(capture_file),
                MOCK_GH_DOWNLOADED=str(root / "gh-downloaded"),
                MOCK_GH_STATE=str(root / "gh-server.json"),
                MOCK_GH_GETCOUNT=str(root / "gh-getcount"),
            )
            proc = subprocess.run(
                ["bash", "-c", self.script],
                cwd=root,
                env=env,
                capture_output=True,
                text=True,
            )
            calls = [json.loads(line) for line in log_file.read_text().splitlines()]
            self.captured = [
                json.loads(line)
                for line in capture_file.read_text().splitlines()
            ]
            state_file = root / "gh-server.json"
            self.final_state = (
                json.loads(state_file.read_text()) if state_file.exists() else None
            )
        return proc, calls

    @staticmethod
    def calls_of(calls, *prefix):
        return [c for c in calls if c[: len(prefix)] == list(prefix)]

    def edited_bodies(self):
        return [c for c in self.captured if c["argv"][:2] == ["release", "edit"]]

    def test_valid_reuse_syncs_notes_without_create(self):
        # Annotated and lightweight tags both peel to a commit sha through
        # the commits API, so the step verdict must be identical for both;
        # the tag shape lives on the server side of `gh api commits/<tag>`.
        for tag_shape in ("annotated", "lightweight"):
            with self.subTest(tag_shape=tag_shape):
                proc, calls = self.run_publish(reuse_scenario())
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
        # Each required asset on its own must be named when absent.
        for missing, present in (
            ("SHA256SUMS", [LINUX_ASSET]),
            (LINUX_ASSET, ["SHA256SUMS"]),
        ):
            with self.subTest(missing=missing):
                proc, calls = self.run_publish(
                    {"release_exists": True, "tag_sha": GITHUB_SHA,
                     "assets": present}
                )
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn("missing required asset %s" % missing, proc.stderr)
                self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_unresolvable_tag_surfaces_as_lookup_error(self):
        # The commits API answered but the tag resolves to nothing (empty
        # target): a distinct condition from an API failure, and it must
        # name the tag without ever routing to create.
        proc, calls = self.run_publish(
            {"release_exists": True, "tag_sha": "",
             "assets": [LINUX_ASSET, "SHA256SUMS"]}
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("does not resolve to a commit", proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "create"), [])
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_missing_release_takes_create_path_with_verify_tag(self):
        proc, calls = self.run_publish({"release_exists": False})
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
                "release_lookup_error": {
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

    def test_step_classifies_existence_by_rest_status_not_cli_text(self):
        # coderabbit minor: existence must come from the REST releases/tags
        # endpoint (HTTP status verdict), and `gh release view` (whose error
        # text cannot separate absence from a failed lookup) must not be used
        # by this step at all.
        code = "\n".join(
            line
            for line in self.script.splitlines()
            if not line.strip().startswith("#")
        )
        self.assertIn("repos/$GITHUB_REPOSITORY/releases/tags/$version", code)
        self.assertNotIn("gh release view", code)

    # -- Round 3: published bytes must be tied to the gated build -----------

    def test_published_archive_content_mismatch_fails(self):
        # exordy finding 3+4: names present but different bytes must not pass.
        published = published_matching()
        published[LINUX_ASSET] = "tampered-bytes"
        proc, calls = self.run_publish(reuse_scenario(published_assets=published))
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("differ from the gated build", proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])
        self.assertEqual(self.calls_of(calls, "release", "create"), [])

    def test_published_checksum_digest_mismatch_fails(self):
        # Archive bytes match but the published SHA256SUMS names a different
        # digest: provenance is not proven, reuse must fail naming it.
        published = published_matching()
        published["SHA256SUMS"] = "%s  %s\n" % ("0" * 64, LINUX_ASSET)
        proc, calls = self.run_publish(reuse_scenario(published_assets=published))
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("SHA256SUMS", proc.stderr)
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])
        self.assertEqual(self.calls_of(calls, "release", "create"), [])

    def test_reuse_downloads_published_assets_before_verdict(self):
        # The verdict is only meaningful when the download actually ran.
        proc, calls = self.run_publish(reuse_scenario())
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(self.calls_of(calls, "release", "download")), 1)

    # -- Round 3: draft state -----------------------------------------------

    def test_draft_release_is_published_after_verification(self):
        # exordy finding 2: a verified draft must not stay green while
        # remaining unpublished.
        proc, calls = self.run_publish(reuse_scenario(draft=True))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        edits = self.calls_of(calls, "release", "edit")
        self.assertEqual(len(edits), 1)
        self.assertIn("--draft=false", edits[0])

    def test_draft_not_published_when_assets_unverified(self):
        # Publishing must follow verification, never precede it.
        published = published_matching()
        published[LINUX_ASSET] = "tampered-bytes"
        proc, calls = self.run_publish(
            reuse_scenario(draft=True, published_assets=published)
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_notes_sync_uses_body_refreshed_after_asset_verification(self):
        # coderabbit minor (round 4): a maintainer may edit the release body
        # while the published assets are being downloaded. The notes sync
        # and the draft decision must read the body/draft state AFTER that
        # verification, otherwise the maintainer's edit is silently reverted
        # by `gh release edit --notes-file` writing the pre-download body.
        old_body = GEN_START + "\n\nold block\n" + GEN_END
        late_prefix = "Maintainer edit added during the download.\n\n"
        proc, calls = self.run_publish(
            reuse_scenario(body=old_body, body_late=late_prefix + old_body)
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        edits = self.edited_bodies()
        self.assertEqual(len(edits), 1)
        self.assertIn(late_prefix, edits[0]["notes"])

    def test_edit_landing_around_the_write_is_resynced_not_reverted(self):
        # coderabbit round 5: an edit landing after the re-lookup and
        # around our write must not be reverted. The sync reads the
        # release back after writing; a diverging read-back means a
        # concurrent edit landed, so the loop re-syncs on the latest body
        # (the maintainer's edit survives) instead of silently
        # overwriting it.
        old_body = GEN_START + "\nold block\n" + GEN_END
        maintainer = "Maintainer edit around the write window.\n\n"
        conflict = maintainer + old_body
        proc, calls = self.run_publish(
            reuse_scenario(body=old_body, conflict_body=conflict)
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        edits = self.edited_bodies()
        self.assertEqual(len(edits), 2)
        self.assertNotIn(maintainer, edits[0]["notes"])
        self.assertIn(maintainer, edits[1]["notes"])
        self.assertIn("Harness notes.", edits[1]["notes"])
        self.assertNotIn("old block", edits[1]["notes"])

    def test_edit_landing_between_read_and_write_is_resynced(self):
        # coderabbit round 6: the sync reads the release body and then
        # writes it back; GitHub supports no conditional write for release
        # bodies, so a maintainer edit landing inside that window is
        # overwritten by the write and invisible to the post-write
        # read-back (which then matches our own body). The step re-reads
        # the release immediately before the write and compares it with
        # the body the sync was computed from: the landed edit is observed
        # and re-synced around instead of silently reverted.
        old_body = GEN_START + "\nold block\n" + GEN_END
        maintainer = "Maintainer edit between read and write.\n\n"
        proc, calls = self.run_publish(
            reuse_scenario(
                body=old_body,
                edit_after_reads=2,
                edit_body=maintainer + old_body,
            )
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIsNotNone(self.final_state)
        self.assertIn(maintainer.strip(), self.final_state["body"])
        self.assertIn("Harness notes.", self.final_state["body"])
        self.assertNotIn("old block", self.final_state["body"])
        # The blind first write never happens: the pre-write re-read aborts
        # it, so exactly one release edit lands, carrying the edit.
        edits = self.edited_bodies()
        self.assertEqual(len(edits), 1)
        self.assertIn(maintainer, edits[0]["notes"])

    def test_persistent_edit_conflict_exhausts_and_fails_closed(self):
        # When the maintainer keeps editing, the loop stops after a
        # bounded number of attempts and fails loudly instead of racing
        # forever or blindly overwriting their body.
        old_body = GEN_START + "\nold block\n" + GEN_END
        always = "Persistent conflicting edit.\n\n" + old_body
        proc, calls = self.run_publish(
            reuse_scenario(body=old_body, conflict_body_always=always)
        )
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("refusing to overwrite", proc.stderr.lower())
        self.assertEqual(self.calls_of(calls, "release", "create"), [])

    def test_published_release_needs_no_draft_flag_flip(self):
        proc, calls = self.run_publish(reuse_scenario(draft=False, body="x" * 5))
        # body has no markers -> preserved; not a draft -> no flags beyond
        # a possible notes sync, and here nothing changes at all.
        self.assertEqual(proc.returncode, 0, proc.stderr)
        edits = self.calls_of(calls, "release", "edit")
        self.assertEqual(edits, [])

    # -- Round 3: notes sync must preserve surrounding edits ----------------

    def test_reuse_preserves_body_outside_generated_block(self):
        # exordy finding 1: the sync replaces only the marker-delimited
        # generated block; maintainer text and the macOS-assets status note
        # around it survive untouched.
        old_generated = "# Release %s\n\nStale notes.\n" % VERSION
        status_note = (
            "\n\n<!-- macos-assets-missing:start -->\n"
            "**Note:** macOS assets are not available.\n"
            "<!-- macos-assets-missing:end -->\n"
        )
        body = GEN_START + "\n" + old_generated + GEN_END + status_note
        proc, calls = self.run_publish(reuse_scenario(body=body))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        edits = self.edited_bodies()
        self.assertEqual(len(edits), 1)
        notes = edits[0]["notes"]
        self.assertIn("Harness notes.", notes)
        self.assertNotIn("Stale notes.", notes)
        self.assertIn("macos-assets-missing:start", notes)
        self.assertIn("macos-assets-missing:end", notes)

    def test_reuse_fills_empty_body_with_wrapped_notes(self):
        proc, calls = self.run_publish(reuse_scenario(body=""))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        edits = self.edited_bodies()
        self.assertEqual(len(edits), 1)
        self.assertIn(GEN_START, edits[0]["notes"])
        self.assertIn(GEN_END, edits[0]["notes"])
        self.assertIn("Harness notes.", edits[0]["notes"])

    def test_reuse_preserves_unmarked_body(self):
        # A body without the generated markers (manual notes or a legacy
        # release) is external content: sync must not overwrite it.
        proc, calls = self.run_publish(
            reuse_scenario(body="# Hand-written announcement\n\nPlease try it.\n")
        )
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn("preserving", proc.stdout.lower())
        self.assertEqual(self.calls_of(calls, "release", "edit"), [])

    def test_create_path_publishes_marker_wrapped_notes(self):
        proc, calls = self.run_publish({"release_exists": False})
        self.assertEqual(proc.returncode, 0, proc.stderr)
        creates = [c for c in self.captured if c["argv"][:2] == ["release", "create"]]
        self.assertEqual(len(creates), 1)
        self.assertIn(GEN_START, creates[0]["notes"])
        self.assertIn("Harness notes.", creates[0]["notes"])


class ReleaseBodySyncScriptTest(unittest.TestCase):
    """Direct unit tests for packages/native/scripts/release-body-sync.py."""

    def setUp(self):
        self.sync = load_sync_module()

    def test_generated_markers_match_the_sync_script(self):
        self.assertEqual(self.sync.MARKER_START, GEN_START)
        self.assertEqual(self.sync.MARKER_END, GEN_END)

    def test_wrap_round_trip(self):
        wrapped = self.sync.wrap("# V\n\nnotes\n")
        self.assertIn(GEN_START, wrapped)
        self.assertIn(GEN_END, wrapped)
        self.assertIn("# V", wrapped)

    def test_empty_existing_is_written(self):
        result = self.sync.sync_body("", "# V\n\ngen\n")
        self.assertEqual(result[0], "written")
        self.assertIn("# V", result[1])
        self.assertIn(GEN_START, result[1])

    def test_marker_block_replaced_internally(self):
        existing = (
            GEN_START + "\nold\n" + GEN_END + "\n\ntrailing note\n"
        )
        verdict, body = self.sync.sync_body(existing, "# new\n")
        self.assertEqual(verdict, "replaced")
        self.assertIn("# new", body)
        self.assertNotIn("old", body)
        self.assertIn("trailing note", body)

    def test_identical_block_is_unchanged(self):
        generated = "# V\n\ngen\n"
        existing = GEN_START + "\n" + generated + GEN_END
        verdict, body = self.sync.sync_body(existing, generated)
        self.assertEqual(verdict, "unchanged")
        self.assertEqual(body, existing)

    def test_unmarked_body_preserved(self):
        verdict, body = self.sync.sync_body("# manual\n", "# gen\n")
        self.assertEqual(verdict, "preserved")
        self.assertEqual(body, "# manual\n")

    def test_corrupt_markers_preserved(self):
        verdict, body = self.sync.sync_body(GEN_START + "\nbroken\n", "# gen\n")
        self.assertEqual(verdict, "preserved")


if __name__ == "__main__":
    unittest.main()
