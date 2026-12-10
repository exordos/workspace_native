"""Guard the Linux jobs required on GitHub's composed merge-queue revision."""

import importlib.util
import pathlib
import unittest

import yaml

WORKFLOW = pathlib.Path(__file__).resolve().parents[3] / ".github/workflows/linux-release.yml"


def _load_note_script():
    path = pathlib.Path(__file__).resolve().parents[1] / "scripts" / "macos-assets-note.py"
    spec = importlib.util.spec_from_file_location("macos_assets_note", path)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class MergeGroupWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.workflow = yaml.load(WORKFLOW.read_text(), Loader=yaml.BaseLoader)
        cls.jobs = cls.workflow["jobs"]

    def test_queue_requests_the_same_gates_as_pull_requests(self):
        self.assertEqual(self.workflow["on"]["merge_group"]["types"], ["checks_requested"])
        gate_events = (
            "github.event_name == 'pull_request'",
            "github.event_name == 'merge_group'",
            "github.ref == 'refs/heads/master'",
        )
        self.assertIn(" || ".join(gate_events), self.jobs["headless-tests"]["if"])
        for name, dependency in (("quick-linux", "headless-tests"), ("full-gate-linux", "full-gate")):
            with self.subTest(job=name):
                report = self.jobs[name]
                self.assertEqual(report["needs"], dependency)
                guard = report["if"]
                prefix = "${{ !cancelled() && ("
                suffix = ") }}"
                self.assertTrue(guard.startswith(prefix) and guard.endswith(suffix))
                self.assertEqual(tuple(guard[len(prefix):-len(suffix)].split(" || ")), gate_events)

    def test_expensive_jobs_wait_for_success_of_the_previous_stage(self):
        for job, dependency in (
            ("headless-tests", "package-linux"),
            ("full-gate-build", "quick-linux"),
            ("full-gate", "full-gate-build"),
            ("macos-release", "package-linux"),
        ):
            with self.subTest(job=job):
                self.assertEqual(self.jobs[job].get("needs"), dependency)
                self.assertIn(f"needs.{dependency}.result == 'success'", self.jobs[job]["if"])
        self.assertIn("github.base_ref != 'master'", self.jobs["headless-tests"]["if"])

    def test_linux_ci_stops_scheduling_tests_on_failure(self):
        for name in ("headless-tests", "full-gate"):
            with self.subTest(job=name):
                self.assertEqual(self.jobs[name]["strategy"]["fail-fast"], "true")
        for name in ("headless-tests", "package-linux"):
            with self.subTest(job=name):
                job = self.jobs[name]
                self.assertEqual(job["env"].get("QTEST_FATAL_FAIL"), "1")
                run = next(step["run"] for step in job["steps"]
                           if "ctest --test-dir" in step.get("run", ""))
                self.assertIn("--stop-on-failure", run)

    def test_full_gate_reports_a_failed_or_skipped_shard_as_failure(self):
        step = self.jobs["full-gate-linux"]["steps"][0]
        self.assertEqual(step["env"]["RESULT"], "${{ needs.full-gate.result }}")
        self.assertEqual(step["run"], 'test "$RESULT" = success')

    def test_all_gates_check_out_the_event_revision(self):
        for job in ("package-linux", "headless-tests", "full-gate-build", "full-gate"):
            with self.subTest(job=job):
                checkout = next(step for step in self.jobs[job]["steps"]
                                if step.get("uses", "").startswith("actions/checkout@"))
                self.assertNotIn("ref", checkout.get("with", {}))

    def test_queue_builds_the_package_without_publishing_it(self):
        package = self.jobs["package-linux"]
        self.assertIn("github.event_name != 'pull_request' || github.base_ref == 'master'", package["if"])
        artifacts = [step for step in package["steps"] if step.get("uses", "").startswith("actions/upload-artifact@")]
        self.assertTrue(artifacts)
        for artifact in artifacts:
            self.assertEqual(set(artifact["if"].split(" || ")), {
                "github.event_name == 'push'", "github.event_name == 'workflow_dispatch'"})
        self.assertFalse(any("gh release create" in step.get("run", "") for step in package["steps"]))

    def test_macos_packaging_is_invoked_only_on_tags(self):
        macos_release = self.jobs["macos-release"]
        release_event = "github.event_name == 'push' && github.ref_type == 'tag'"
        self.assertIn(release_event, macos_release["if"])
        self.assertEqual(macos_release["with"], {"macos_release": "true"})
        workflow_path = WORKFLOW.parent / "desktop-platform-packages.yml"
        desktop_workflow = yaml.load(workflow_path.read_text(), Loader=yaml.BaseLoader)
        credentials = {
            "MACOS_CERTIFICATE_P12_BASE64", "MACOS_CERTIFICATE_PASSWORD", "APPLE_API_PRIVATE_KEY_P8_BASE64",
            "APPLE_API_KEY_ID", "APPLE_API_ISSUER_ID",
        }
        self.assertEqual(macos_release["secrets"], {
            name: f"${{{{ secrets.{name} }}}}" for name in credentials
        })
        declared_secrets = desktop_workflow["on"]["workflow_call"]["secrets"]
        self.assertEqual(declared_secrets, {name: {"required": "true"} for name in credentials})
        signing = desktop_workflow["jobs"]["sign-macos"]
        self.assertEqual(signing["environment"], "macos-release")

    def test_linux_release_publishes_without_waiting_for_apple_signing(self):
        # Issue #1403: the Linux publication must depend only on the Linux gate
        # Verdict; Apple signing may never withhold the Linux assets again.
        publish = self.jobs["publish-release"]
        release_event = "github.event_name == 'push' && github.ref_type == 'tag'"
        self.assertIn(release_event, publish["if"])
        self.assertEqual(publish["needs"], "package-linux")
        self.assertIn("needs.package-linux.result == 'success'", publish["if"])
        steps = publish["steps"]
        self.assertFalse(any(step.get("with", {}).get("name", "").startswith("signed-desktop")
                             for step in steps))
        publish_command = next(step["run"] for step in steps if "gh release create" in step.get("run", ""))
        self.assertIn('"assets/$linux"', publish_command)
        self.assertIn("assets/linux/SHA256SUMS", publish_command)
        self.assertNotIn("$arm64", publish_command)
        self.assertNotIn("macos-x64", publish_command)

    def test_signed_macos_assets_attach_to_the_published_release(self):
        attach = self.jobs["publish-macos-assets"]
        guard = attach["if"]
        self.assertTrue(guard.startswith("${{ always() &&"))
        self.assertIn("github.event_name == 'push' && github.ref_type == 'tag'", guard)
        self.assertIn("needs.publish-release.result == 'success'", guard)
        # Issue #1416: attach keys per attempt on the SIGNING verdict, not on
        # The whole-leg result - an infra-cancelled launch step surfaces to the
        # Caller as a whole-leg failure and must not withhold signed assets.
        # A launch step that genuinely FAILED still withholds (launch_result
        # == 'failure' blocks the attempt branch).
        for attempt in ("macos-release", "macos-release-retry", "macos-release-retry-2"):
            self.assertIn(
                f"needs.{attempt}.outputs.sign_result == 'success'", guard)
            self.assertIn(
                f"needs.{attempt}.outputs.launch_result != 'failure'", guard)
        self.assertEqual(set(attach["needs"]), {
            "publish-release", "macos-release", "macos-release-retry", "macos-release-retry-2",
        })
        steps = attach["steps"]
        downloaded = {step.get("with", {}).get("name") for step in steps}
        self.assertIn("workspace-native-linux-${{ github.sha }}", downloaded)
        # /4: each verdict must be bound to its OWN
        # Artifact. Retries re-upload inside the same run under one shared
        # Name, so a later failed launch could leave its artifact for an
        # Earlier attempt's verdict to publish. The attach keys on the
        # Latest eligible attempt's suffixed artifact only.
        self.assertIn(
            "signed-desktop-macos-arm64${{ steps.pick.outputs.attempt_suffix }}",
            downloaded)
        pick = next(step for step in steps if step.get("id") == "pick")
        chooser = pick["run"]
        for attempt, suffix in (
            ("macos-release", None),
            ("macos-release-retry", "-retry-1"),
            ("macos-release-retry-2", "-retry-2"),
        ):
            with self.subTest(attempt=attempt):
                self.assertIn(
                    f'needs.{attempt}.outputs.sign_result }}}}" = success', chooser)
                self.assertIn(
                    f'needs.{attempt}.outputs.launch_result }}}}" != failure', chooser)
                if suffix is not None:
                    self.assertIn(f'suffix="{suffix}"', chooser)
        upload = next(step["run"] for step in steps if "gh release upload" in step.get("run", ""))
        self.assertIn("--clobber", upload)
        self.assertIn('"assets/macos/$arm64_image#macOS Apple Silicon (DMG)"', upload)
        self.assertIn("assets/macos/$arm64", upload)
        self.assertIn("assets/SHA256SUMS", upload)

    def test_successful_attach_removes_the_missing_assets_note(self):
        # A successful recovery run must not leave
        # An earlier run's missing-assets note on the release.
        attach = self.jobs["publish-macos-assets"]
        attach_steps = "\n".join(step.get("run", "") for step in attach["steps"])
        self.assertIn("gh release view", attach_steps)
        self.assertIn("--json body", attach_steps)
        self.assertIn("macos-assets-note.py remove", attach_steps)
        self.assertIn("gh release edit", attach_steps)

    def test_note_cleanup_failure_does_not_report_assets_as_missing(self):
        # The note retraction
        # Runs AFTER the assets are already published. If it fails (transient
        # API error), the report job must not then claim the assets are
        # Missing - the report keys on the upload verdict, not the job verdict.
        attach = self.jobs["publish-macos-assets"]
        upload_step = next(step for step in attach["steps"]
                           if "gh release upload" in step.get("run", ""))
        self.assertEqual(upload_step.get("id"), "attach")
        upload = upload_step["run"]
        self.assertIn('echo "assets_uploaded=true" >> "$GITHUB_OUTPUT"', upload)
        # The upload step must not also carry the note cleanup: a failure of
        # The cleanup must be observable separately from the upload verdict
        self.assertNotIn("macos-assets-note.py", upload)
        self.assertEqual(
            attach["outputs"]["assets_uploaded"],
            "${{ steps.attach.outputs.assets_uploaded }}")
        report = self.jobs["report-macos-assets-missing"]
        self.assertIn(
            "needs.publish-macos-assets.outputs.assets_uploaded != 'true'",
            report["if"])

    def test_missing_macos_assets_are_noted_on_the_release(self):
        # Issue #1416: when the Linux release published but no attach ran
        # (signing failed or launch verification genuinely failed), the absence
        # Is stated on the release instead of staying silent.
        report = self.jobs["report-macos-assets-missing"]
        guard = report["if"]
        self.assertIn("always()", guard)
        self.assertIn("github.event_name == 'push' && github.ref_type == 'tag'", guard)
        self.assertIn("needs.publish-release.result == 'success'", guard)
        self.assertIn("needs.publish-macos-assets.result != 'success'", guard)
        self.assertEqual(
            set(report["needs"]), {"publish-release", "publish-macos-assets"})
        note_step = next(
            step["run"] for step in report["steps"]
            if "gh release edit" in step.get("run", ""))
        # The note text itself lives in macos-assets-note.py (unit-tested);
        # The job contract is the append-to-current-body wiring below.
        self.assertIn("--notes-file", note_step)
        # The note is appended to the CURRENT
        # Release body (idempotent marker block), never a regenerated body
        # Replacing the published one - edits made while the macOS leg was
        # Running must survive the report.
        self.assertIn("gh release view", note_step)
        self.assertIn("--json body", note_step)
        self.assertIn("macos-assets-note.py add", note_step)
        self.assertNotIn("release-notes.py", note_step)

    def test_missing_assets_report_checks_the_published_asset_set(self):
        # The attempt's upload verdict alone can mislead - a failed-jobs
        # re-run after an earlier successful upload reaches the report with
        # an empty verdict while the release already carries the macOS
        # assets. The note must look at the published asset set before
        # claiming absence, and only a COMPLETE set may suppress it: both
        # macOS archives plus a SHA256SUMS that lists both of them, so a
        # partial upload cannot hide the absence.
        report = self.jobs["report-macos-assets-missing"]
        note_step = next(
            step["run"] for step in report["steps"]
            if "gh release edit" in step.get("run", ""))
        self.assertIn("--json assets", note_step)
        self.assertLess(note_step.index("--json assets"),
                        note_step.index("macos-assets-note.py add"))
        # Both expected archive filenames are named explicitly...
        self.assertIn("macos-arm64.zip", note_step)
        self.assertIn("macos-arm64.dmg", note_step)
        # ...and the published SHA256SUMS asset is read back and required
        # to list both of them.
        self.assertIn("gh release download", note_step)
        self.assertLess(note_step.index("--json assets"),
                        note_step.index("SHA256SUMS"))
        # A probe that accepts any single macOS asset hides partial uploads.
        self.assertNotIn("| any", note_step)

    def test_checksum_download_error_fails_the_note_job_for_retry(self):
        # A transient download error is not evidence of absence. When the
        # published SHA256SUMS asset is listed but downloading it fails
        # (CLI or network fault), the job must fail for retry instead of
        # falling through to the note that labels a complete release as
        # missing its macOS assets.
        report = self.jobs["report-macos-assets-missing"]
        note_step = next(
            step["run"] for step in report["steps"]
            if "gh release edit" in step.get("run", ""))
        # The download must not sit inside the presence chain: its failure
        # there is indistinguishable from an absent checksums asset.
        self.assertNotIn("&& gh release download", note_step)
        self.assertIn("if ! gh release download", note_step)
        download_at = note_step.index("if ! gh release download")
        # After a failed download the step must terminate with failure so
        # the report is retried, not continue into the note append.
        self.assertIn("exit 1", note_step[download_at:download_at + 400])

    def test_note_recovery_points_at_failed_jobs_not_a_whole_rerun(self):
        # A full re-run of the tag workflow fails at its publish step (the
        # release already exists), so the note must not send the reader
        # there; the working recovery is a re-run of the failed jobs, which
        # reuses the successful publish.
        module = _load_note_script()
        self.assertNotIn("Re-run this tag's workflow", module.NOTE)
        self.assertIn("re-run the failed jobs of this tag's workflow run",
                      module.NOTE)

    def test_macos_signing_is_retried_after_an_infra_cancel(self):
        attempt_suffixes = {
            "macos-release-retry": "-retry-1",
            "macos-release-retry-2": "-retry-2",
        }
        previous = "macos-release"
        for retry in ("macos-release-retry", "macos-release-retry-2"):
            job = self.jobs[retry]
            with self.subTest(job=retry):
                self.assertEqual(job.get("needs"), previous)
                self.assertTrue(job["if"].startswith("${{ always() &&"))
                self.assertIn("github.ref_type == 'tag'", job["if"])
                self.assertIn(f"needs.{previous}.result == 'cancelled'", job["if"])
                self.assertEqual(job["uses"], "./.github/workflows/desktop-platform-packages.yml")
                # /4: every attempt must upload its
                # Signed bundle under a unique artifact name, so a verdict can
                # Never authorize another attempt's artifact.
                self.assertEqual(job["with"], {
                    "macos_release": "true",
                    "attempt_suffix": attempt_suffixes[retry],
                })
                self.assertEqual(job["secrets"], self.jobs["macos-release"]["secrets"])
            previous = retry
        desktop = yaml.load((WORKFLOW.parent / "desktop-platform-packages.yml").read_text(),
                            Loader=yaml.BaseLoader)
        call_inputs = desktop["on"]["workflow_call"]["inputs"]
        self.assertEqual(call_inputs["attempt_suffix"]["default"], "")
        self.assertEqual(call_inputs["attempt_suffix"]["type"], "string")
        sign_upload = next(step for step in desktop["jobs"]["sign-macos"]["steps"]
                           if step.get("uses", "").startswith("actions/upload-artifact@"))
        self.assertEqual(
            sign_upload["with"]["name"],
            "signed-desktop-${{ matrix.platform }}${{ inputs.attempt_suffix }}")
        launch_download = next(step for step in desktop["jobs"]["launch"]["steps"]
                               if step.get("uses", "").startswith("actions/download-artifact@"))
        self.assertEqual(
            launch_download["with"]["name"],
            "${{ inputs.macos_release && 'signed-desktop' || 'desktop' }}-${{ matrix.platform }}"
            "${{ inputs.attempt_suffix }}")
        for job_name in ("package", "sign-macos"):
            uploads = [step for step in desktop["jobs"][job_name]["steps"]
                       if step.get("uses", "").startswith("actions/upload-artifact@")]
            self.assertTrue(uploads)
            for step in uploads:
                with self.subTest(job=job_name):
                    self.assertEqual(step["with"].get("overwrite"), "true")


class MacOSAssetsNoteTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.note = _load_note_script()

    def test_add_appends_the_note_after_the_existing_body(self):
        body = "# Release 1.2.3\n\nReal notes.\n"
        text, changed = self.note.add_note(body)
        self.assertTrue(changed)
        self.assertTrue(text.startswith("# Release 1.2.3\n\nReal notes.\n"))
        self.assertIn("macOS assets are not available", text)

    def test_add_is_idempotent_and_preserves_edits(self):
        body = "# Release\n\nManually corrected notes.\n"
        once, first = self.note.add_note(body)
        twice, changed = self.note.add_note(once)
        self.assertTrue(first)
        self.assertFalse(changed)
        self.assertEqual(once, twice)
        self.assertEqual(twice.count(self.note.MARKER_START), 1)

    def test_remove_takes_the_note_back_and_keeps_everything_else(self):
        body = "# Release\n\nManual edit during the retry window.\n"
        noted, _ = self.note.add_note(body)
        restored, changed = self.note.remove_note(noted)
        self.assertTrue(changed)
        self.assertEqual(restored, body)

    def test_remove_on_a_note_free_body_is_a_no_op(self):
        body = "# Release\n\nPlain notes.\n"
        text, changed = self.note.remove_note(body)
        self.assertFalse(changed)
        self.assertEqual(text, body)


if __name__ == "__main__":
    unittest.main()
