"""Guard the macOS asset-drop hardening from issue #1481.

The 0.82.1 release published without macOS assets while the whole run stayed
green: the package leg was infra-cancelled, the reusable workflow's own verdict
job still completed, the caller job result was masked (not 'cancelled'), so the
retry chain keyed on the masked result never fired and the note-only report job
left the run green. The hardening has three parts and each gets a guard here:

1. desktop-platform-packages.yml publishes an aggregated package_result output.
2. Both macOS retry jobs fire on the package_result cancelled shape as well.
3. report-macos-assets-missing ends the run RED after posting the note, while
   the already-published complete-set path stays green.
"""

import os
import pathlib
import tempfile
import unittest

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[3]
LINUX_WORKFLOW = ROOT / ".github" / "workflows" / "linux-release.yml"
PLATFORM_WORKFLOW = ROOT / ".github" / "workflows" / "desktop-platform-packages.yml"


class MacosRetryVerdictWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.linux = yaml.load(LINUX_WORKFLOW.read_text(), Loader=yaml.BaseLoader)
        cls.platform = yaml.load(PLATFORM_WORKFLOW.read_text(), Loader=yaml.BaseLoader)

    # --- part 1: the reusable publishes the package verdict ---

    def test_verdict_job_publishes_package_result_output(self):
        verdict = self.platform["jobs"]["verdict"]
        self.assertIn("package_result", verdict["outputs"])
        call_outputs = self.platform["on"]["workflow_call"]["outputs"]
        self.assertIn("package_result", call_outputs)
        self.assertEqual(
            call_outputs["package_result"]["value"],
            "${{ jobs.verdict.outputs.package_result }}",
        )
        steps = {step.get("id"): step for step in verdict["steps"]}
        self.assertIn("verdict", steps)
        self.assertIn("PACKAGE_RESULTS", steps["verdict"]["env"])
        self.assertIn(
            "toJSON(needs.package.results)", steps["verdict"]["env"]["PACKAGE_RESULTS"]
        )

    def _verdict_program(self):
        verdict = self.platform["jobs"]["verdict"]
        run = next(step["run"] for step in verdict["steps"] if step.get("id") == "verdict")
        lines = run.splitlines()
        start = next(i for i, line in enumerate(lines) if line.strip() == "python3 - <<'PY'") + 1
        end = next(i for i, line in enumerate(lines[start:], start) if line.strip() == "PY")
        return "\n".join(lines[start:end])

    def test_package_verdict_aggregation(self):
        program = self._verdict_program()
        cases = (
            ('{"a": {"result": "success"}, "b": {"result": "success"}}', "success"),
            ('{"a": {"result": "cancelled"}, "b": {"result": "success"}}', "cancelled"),
            ('{"a": {"result": "failure"}}', "failure"),
            ("{}", "success"),
        )
        for payload, expected in cases:
            with self.subTest(payload=payload):
                env = dict(os.environ, PACKAGE_RESULTS=payload)
                with tempfile.TemporaryDirectory() as tmp:
                    out = pathlib.Path(tmp) / "github_output"
                    out.write_text("")
                    env["GITHUB_OUTPUT"] = str(out)
                    prev = dict(os.environ)
                    os.environ.update(env)
                    try:
                        exec(compile(program, "<verdict>", "exec"), {})
                    finally:
                        os.environ.clear()
                        os.environ.update(prev)
                    self.assertEqual(
                        out.read_text().strip(), f"package_result={expected}"
                    )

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
