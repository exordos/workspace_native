"""Guard the Linux jobs required on GitHub's composed merge-queue revision."""

import pathlib
import unittest

import yaml


WORKFLOW = pathlib.Path(__file__).resolve().parents[3] / ".github/workflows/linux-release.yml"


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
        # verdict; Apple signing may never withhold the Linux assets again.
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
        # the whole-leg result - an infra-cancelled launch step surfaces to the
        # caller as a whole-leg failure and must not withhold signed assets.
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
        self.assertIn("signed-desktop-macos-arm64", downloaded)
        upload = next(step["run"] for step in steps if "gh release upload" in step.get("run", ""))
        self.assertIn("--clobber", upload)
        self.assertIn('"assets/macos/$arm64_image#macOS Apple Silicon (DMG)"', upload)
        self.assertIn("assets/macos/$arm64", upload)
        self.assertIn("assets/SHA256SUMS", upload)

    def test_missing_macos_assets_are_noted_on_the_release(self):
        # Issue #1416: when the Linux release published but no attach ran
        # (signing failed or launch verification genuinely failed), the absence
        # is stated on the release instead of staying silent.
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
        self.assertIn("macOS assets are not available", note_step)
        self.assertIn("--notes-file", note_step)

    def test_macos_signing_is_retried_after_an_infra_cancel(self):
        previous = "macos-release"
        for retry in ("macos-release-retry", "macos-release-retry-2"):
            job = self.jobs[retry]
            with self.subTest(job=retry):
                self.assertEqual(job.get("needs"), previous)
                self.assertTrue(job["if"].startswith("${{ always() &&"))
                self.assertIn("github.ref_type == 'tag'", job["if"])
                self.assertIn(f"needs.{previous}.result == 'cancelled'", job["if"])
                self.assertEqual(job["uses"], "./.github/workflows/desktop-platform-packages.yml")
                self.assertEqual(job["with"], {"macos_release": "true"})
                self.assertEqual(job["secrets"], self.jobs["macos-release"]["secrets"])
            previous = retry
        desktop = yaml.load((WORKFLOW.parent / "desktop-platform-packages.yml").read_text(),
                            Loader=yaml.BaseLoader)
        for job_name in ("package", "sign-macos"):
            uploads = [step for step in desktop["jobs"][job_name]["steps"]
                       if step.get("uses", "").startswith("actions/upload-artifact@")]
            self.assertTrue(uploads)
            for step in uploads:
                with self.subTest(job=job_name):
                    self.assertEqual(step["with"].get("overwrite"), "true")


if __name__ == "__main__":
    unittest.main()
