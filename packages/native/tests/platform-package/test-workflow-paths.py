"""Verify when native Windows and macOS checks run."""

import pathlib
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
        # GitHub uses YAML 1.2. BaseLoader preserves its literal "on" key.
        cls.packages = yaml.load(
            (WORKFLOWS / "desktop-platform-packages.yml").read_text(), Loader=yaml.BaseLoader
        )
        cls.staging = yaml.load(
            (WORKFLOWS / "windows-file-staging.yml").read_text(), Loader=yaml.BaseLoader
        )

    def test_native_platform_workflows_run_only_on_release_tags(self):
        for workflow in (self.packages, self.staging):
            with self.subTest(workflow=workflow["name"]):
                self.assertEqual(workflow["on"], {"push": {"tags": RELEASE_TAGS}})

    def test_release_builds_and_launches_all_four_architectures(self):
        expected = {
            "windows-x64": "windows-2022",
            "windows-arm64": "windows-11-arm",
            "macos-arm64": "macos-15",
            "macos-x64": "macos-15-intel",
        }
        for job_name in ("package", "launch"):
            with self.subTest(job=job_name):
                targets = self.packages["jobs"][job_name]["strategy"]["matrix"]["include"]
                self.assertEqual(len(targets), len(expected))
                self.assertEqual({row["platform"]: row["runner"] for row in targets}, expected)
        self.assertEqual(self.packages["jobs"]["launch"]["needs"], "package")
        self.assertEqual(self.staging["jobs"]["windows-file-staging"]["runs-on"], "windows-2022")


if __name__ == "__main__":
    unittest.main()
