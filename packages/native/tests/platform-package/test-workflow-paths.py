"""Verify when native Windows and signed macOS checks run."""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

import yaml


WORKFLOWS = pathlib.Path(__file__).resolve().parents[4] / ".github/workflows"
RELEASE_TAGS = [
    "[0-9]+.[0-9]+.[0-9]+",
    "!0[0-9]+.*",
    "!*.0[0-9]+.*",
    "!*.*.0[0-9]+",
]


class DesktopAcceptanceWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # BaseLoader preserves GitHub Actions' literal "on" key.
        cls.workflows = {}
        for name in ("desktop-platform-packages", "windows-file-staging", "linux-release"):
            path = WORKFLOWS / f"{name}.yml"
            cls.workflows[name] = yaml.load(path.read_text(), Loader=yaml.BaseLoader)

    def test_native_platform_workflows_run_only_on_release_tags(self):
        packages = self.workflows["desktop-platform-packages"]
        staging = self.workflows["windows-file-staging"]
        self.assertEqual(set(packages["on"]), {"workflow_call", "push"})
        self.assertEqual(staging["on"], {"push": {"tags": RELEASE_TAGS}})
        self.assertEqual(packages["on"]["push"]["tags"], RELEASE_TAGS)
        self.assertEqual(self.workflows["linux-release"]["on"]["push"]["tags"], RELEASE_TAGS)

    def test_tag_paths_build_and_launch_all_four_architectures(self):
        jobs = self.workflows["desktop-platform-packages"]["jobs"]
        select_targets = jobs["targets"]["steps"][0]
        self.assertEqual(select_targets["shell"], "python")
        for prefix, runners in (
            ("windows-", {"windows-x64": "windows-2022", "windows-arm64": "windows-11-arm"}),
            ("macos-", {"macos-arm64": "macos-15", "macos-x64": "macos-15-intel"}),
        ):
            with self.subTest(prefix=prefix), tempfile.TemporaryDirectory() as temp_dir:
                output = pathlib.Path(temp_dir) / "matrix"
                subprocess.run(
                    [sys.executable, "-c", select_targets["run"]],
                    env=dict(os.environ, DESKTOP_PLATFORM=prefix, GITHUB_OUTPUT=str(output), PATH=temp_dir),
                    check=True,
                )
                targets = json.loads(output.read_text().removeprefix("matrix="))["include"]
                self.assertEqual(len(targets), len(runners))
                self.assertEqual({row["platform"]: row["runner"] for row in targets}, runners)

        for job_name in ("package", "sign-macos", "launch"):
            self.assertEqual(jobs[job_name]["strategy"]["matrix"], "${{ fromJSON(needs.targets.outputs.matrix) }}")
            self.assertEqual(jobs[job_name]["strategy"]["fail-fast"], "true")
        self.assertEqual(jobs["sign-macos"]["if"], "inputs.macos_release && github.ref_type == 'tag'")
        self.assertEqual(jobs["sign-macos"]["environment"], "macos-release")
        self.assertEqual(set(jobs["launch"]["needs"]), {"targets", "package", "sign-macos"})
        self.assertIn("needs.package.result == 'success'", jobs["launch"]["if"])
        self.assertIn("!inputs.macos_release || needs.sign-macos.result == 'success'", jobs["launch"]["if"])
        staging_jobs = self.workflows["windows-file-staging"]["jobs"]
        self.assertEqual(staging_jobs["windows-file-staging"]["runs-on"], "windows-2022")

    def test_windows_staging_stops_on_the_first_test_failure(self):
        steps = self.workflows["windows-file-staging"]["jobs"]["windows-file-staging"]["steps"]
        test = next(step for step in steps if "ctest --test-dir" in step.get("run", ""))
        self.assertEqual(test["env"]["QTEST_FATAL_FAIL"], "1")
        self.assertIn("--stop-on-failure", test["run"])


if __name__ == "__main__":
    unittest.main()
