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

    def test_release_waits_for_linux_and_both_signed_macos_archives(self):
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

        publish = self.jobs["publish-release"]
        self.assertEqual(publish["if"], release_event)
        self.assertEqual(set(publish["needs"]), {"package-linux", "macos-release"})
        steps = publish["steps"]
        self.assertTrue(any(step.get("with", {}).get("pattern") == "signed-desktop-macos-*"
                            for step in steps))
        publish_command = next(step["run"] for step in steps if "gh release create" in step.get("run", ""))
        self.assertIn('"assets/$linux"', publish_command)
        self.assertIn('"assets/$arm64_image#macOS Apple Silicon (DMG)"', publish_command)
        self.assertIn('"assets/$intel_image#macOS Intel (DMG)"', publish_command)
        self.assertIn('"assets/$arm64" "assets/$intel" assets/SHA256SUMS', publish_command)


if __name__ == "__main__":
    unittest.main()
