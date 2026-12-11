"""Guard the macOS asset-drop hardening from issue #1481.

The 0.82.1 release published without macOS assets while the whole run stayed
green: the package leg was infra-cancelled, the reusable workflow's own verdict
job still completed, the caller job result was masked (not 'cancelled'), so the
retry chain keyed on the masked result never fired and the note-only report job
left the run green. The hardening has three parts and each gets a guard here:

1. desktop-platform-packages.yml publishes needs.package.result directly as
   the package_result output (the documented aggregated matrix-job verdict:
   github/docs contexts.md defines only needs.<job_id>.result; there is no
   needs.<job_id>.results property - exordy finding 4878249196).
2. Both macOS retry jobs fire on the package_result cancelled shape as well.
3. report-macos-assets-missing ends the run RED after posting the note, while
   the already-published complete-set path stays green.
"""

import importlib.util
import pathlib
import unittest

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[3]
LINUX_WORKFLOW = ROOT / ".github" / "workflows" / "linux-release.yml"
PLATFORM_WORKFLOW = ROOT / ".github" / "workflows" / "desktop-platform-packages.yml"
ASSETS_NOTE_SCRIPT = ROOT / "packages" / "native" / "scripts" / "macos-assets-note.py"


class MacosAssetsNoteTextTest(unittest.TestCase):
    """Guard the missing-assets note wording (exordy finding 4884275210).

    NativeUpdater::check short-circuits with a platform-unavailable verdict
    off Linux (native-updater.cpp `#if !defined(Q_OS_LINUX)`), so macOS has
    no in-app updater at all. The note must therefore ask users to install a
    later macOS release MANUALLY once its assets appear - it must never
    promise that the in-app updater picks the fix up automatically.
    """

    @classmethod
    def setUpClass(cls):
        spec = importlib.util.spec_from_file_location(
            "macos_assets_note", ASSETS_NOTE_SCRIPT
        )
        assert spec is not None and spec.loader is not None
        cls.mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.mod)

    def test_note_renders_into_body(self):
        body, changed = self.mod.add_note("# Release 0.0.0\n\nNotes.")
        self.assertTrue(changed)
        self.assertIn(self.mod.MARKER_START, body)

    def test_note_does_not_promise_in_app_auto_update(self):
        body, _ = self.mod.add_note("release body")
        lowered = body.lower()
        # Any phrasing that tells macOS users the in-app updater will bring
        # the assets later is false on a platform with no updater client.
        self.assertNotIn("updater picks", lowered)
        self.assertNotIn("updates automatically", lowered)

    def test_note_asks_for_manual_installation(self):
        body, _ = self.mod.add_note("release body")
        self.assertIn("manually", body.lower())


class MacosRetryVerdictWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.linux = yaml.load(LINUX_WORKFLOW.read_text(), Loader=yaml.BaseLoader)
        cls.platform = yaml.load(PLATFORM_WORKFLOW.read_text(), Loader=yaml.BaseLoader)

    # --- part 1: the reusable publishes the package verdict ---

    def test_verdict_job_publishes_package_result_output(self):
        verdict = self.platform["jobs"]["verdict"]
        # The verdict must be the documented needs.<job_id>.result aggregate
        # (a plain string: success|failure|cancelled|skipped), published with
        # the same shape as its sign_result / launch_result siblings.
        self.assertEqual(
            verdict["outputs"]["package_result"], "${{ needs.package.result }}"
        )
        call_outputs = self.platform["on"]["workflow_call"]["outputs"]
        self.assertIn("package_result", call_outputs)
        self.assertEqual(
            call_outputs["package_result"]["value"],
            "${{ jobs.verdict.outputs.package_result }}",
        )

    def test_undocumented_results_property_never_returns(self):
        # Regression pin for exordy finding 4878249196: needs.<job_id>.results
        # is NOT a documented GitHub Actions context property (github/docs
        # contexts.md lists only needs.<job_id>.result / .outputs), so any
        # aggregation reading it silently receives null.
        text = PLATFORM_WORKFLOW.read_text()
        self.assertNotIn("needs.package.results", text)
        self.assertNotIn("toJSON(needs.", text)

    # --- part 2: retry chain fires on the masked-caller shape ---

    def test_retry_fires_on_package_result_cancelled(self):
        for job, subject in (
            ("macos-release-retry", "macos-release"),
            ("macos-release-retry-2", "macos-release-retry"),
        ):
            with self.subTest(job=job):
                condition = self.linux["jobs"][job]["if"]
                self.assertIn(f"needs.{subject}.result == 'cancelled'", condition)
                self.assertIn(
                    f"needs.{subject}.outputs.package_result == 'cancelled'", condition
                )

    def test_genuine_failure_stays_out_of_retry_conditions(self):
        # A compile/sign 'failure' must not burn Apple runners automatically;
        # only the infra-cancel shape retriggers the legs.
        for job in ("macos-release-retry", "macos-release-retry-2"):
            with self.subTest(job=job):
                self.assertNotIn("'failure'", self.linux["jobs"][job]["if"])

    # --- part 3: a dropped platform fails the tag run ---

    def test_report_job_fails_after_posting_the_note(self):
        job = self.linux["jobs"]["report-macos-assets-missing"]
        run = "\n".join(step.get("run", "") for step in job["steps"])
        self.assertIn("macos-assets-note.py add", run)
        # Anchor on the FINAL blocking error marker (the earlier one belongs
        # to the SHA256SUMS download-retry corridor, which is green-path OK).
        error_at = run.rindex("::error::")
        self.assertIn("exit 1", run[error_at:])
        self.assertLess(run.index("macos-assets-note.py add"), error_at)

    def test_already_published_complete_set_still_exits_green(self):
        job = self.linux["jobs"]["report-macos-assets-missing"]
        run = "\n".join(step.get("run", "") for step in job["steps"])
        suppress_at = run.index("skipping the note")
        green_exit = run.index("exit 0", suppress_at)
        self.assertLess(green_exit, run.rindex("::error::"))


if __name__ == "__main__":
    unittest.main(verbosity=2)
