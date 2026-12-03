"""Verify the trigger paths and package targets for desktop CI."""

import fnmatch
import json
import os
import pathlib
import subprocess
import tempfile
import unittest

import yaml


ROOT = pathlib.Path(__file__).resolve().parents[4]


class DesktopAcceptanceWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        workflow = (ROOT / ".github/workflows/desktop-platform-packages.yml").read_text()
        # GitHub uses YAML 1.2. BaseLoader preserves its literal "on" key.
        cls.workflow = yaml.load(workflow, Loader=yaml.BaseLoader)

    def test_platform_adapters_and_their_callers_trigger_acceptance(self):
        patterns = self.workflow["on"]["pull_request"]["paths"]
        sources = ROOT / "packages/native/src"
        for source in sources.rglob("*"):
            if source.suffix not in {".cpp", ".mm"}:
                continue
            if '#include "native-platform-shell.h"' not in source.read_text(encoding="utf-8"):
                continue
            path = source.relative_to(ROOT).as_posix()
            with self.subTest(path=path):
                self.assertTrue(any(fnmatch.fnmatchcase(path, pattern) for pattern in patterns), path)

    def test_only_a_pushed_release_tag_schedules_macos(self):
        jobs = self.workflow["jobs"]
        self.assertIn("targets", jobs)
        planner = next(step["run"] for step in jobs["targets"]["steps"] if step.get("id") == "targets")
        for job_name in ("package", "launch"):
            job = jobs[job_name]
            self.assertIn("targets", job["needs"])
            self.assertEqual(job["strategy"]["matrix"], "${{ fromJSON(needs.targets.outputs.matrix) }}")

        windows = {"windows-x64": "windows-2022", "windows-arm64": "windows-11-arm"}
        release = {**windows, "macos-arm64": "macos-15", "macos-x64": "macos-15-intel"}
        for event, ref_type, ref_name, expected in (
            ("pull_request", "branch", "master", windows),
            ("workflow_dispatch", "branch", "master", windows),
            ("workflow_dispatch", "tag", "0.66.0", windows),
            ("push", "branch", "0.66.0", windows),
            ("push", "tag", "0.66.0-rc.1", windows),
            ("push", "tag", "0.66.0", release),
        ):
            with self.subTest(event=event, ref_type=ref_type, ref_name=ref_name), tempfile.TemporaryDirectory() as temp:
                output = pathlib.Path(temp) / "output"
                env = {**os.environ, "GITHUB_EVENT_NAME": event, "GITHUB_REF_TYPE": ref_type,
                       "GITHUB_REF_NAME": ref_name, "GITHUB_OUTPUT": str(output)}
                subprocess.run(["bash", "-eu", "-c", planner], env=env, check=True)
                result = json.loads(output.read_text().removeprefix("matrix="))
                targets = result["include"]
                self.assertEqual(len(targets), len(expected))
                self.assertEqual({row["platform"]: row["runner"] for row in targets}, expected)


if __name__ == "__main__":
    unittest.main()
