"""A source version bump must never relabel an older configured binary build."""
import json
import os
import re
import runpy
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class LinuxPackageTest(unittest.TestCase):
    def test_displayed_transitive_source_versions_match_the_installed_inventory(self):
        verify = runpy.run_path(str(Path(__file__).with_name("verify-installed-runtime.py")))["verify_license_catalog"]
        packages = {"openssl": {"sourcePackage": "openssl", "sourceVersion": "3.5.5-1"},
                    "aom": {"sourcePackage": "aom", "sourceVersion": "3.13.1-2"},
                    "aom-older": {"sourcePackage": "aom", "sourceVersion": "3.13.1-1"}}
        rows = [{"name": "OpenSSL", "version": "3.5.5-1"}, {"name": "aom", "version": "3.13.1-2"},
                {"name": "aom", "version": "3.13.1-1"}]
        verify(rows, packages)
        rows[1]["version"] = "wrong"
        with self.assertRaisesRegex(AssertionError, "License catalog drift"):
            verify(rows, packages)

    def test_bundled_heif_codec_files_are_required_only_for_linux_elf_packages(self):
        # Regression for #670 review finding: the unpacked verification
        # demanded the Linux codec files also for Windows executables, which
        # intentionally lack libheif. The gate must key on the ELF magic, not
        # merely on "not a macOS bundle".
        require = runpy.run_path(str(Path(__file__).with_name("verify-installed-runtime.py")))["require_heif_codec_files"]
        with tempfile.TemporaryDirectory(prefix="cassi-heif-codecs-") as temporary:
            prefix = Path(temporary)
            require(prefix, False)  # Windows/macOS unpacked package: no codec demand
            with self.assertRaisesRegex(AssertionError, "libheif"):
                require(prefix, True)  # Linux ELF package without the bundled tree
            (prefix/"lib"/"heif-plugins").mkdir(parents=True)
            (prefix/"lib"/"libheif.so.1.21.2").write_bytes(b"\x7fELF")
            (prefix/"lib"/"libde265.so.0").write_bytes(b"\x7fELF")
            (prefix/"lib"/"heif-plugins"/"libheif-libde265.so").write_bytes(b"\x7fELF")
            require(prefix, True)

    def test_packaged_licenses_regeneration_carries_the_bundled_font(self):
        # The build-time catalog gets montserrat via CMake's --component
        # entry, and packaging regenerates licenses.json from the installed
        # inventory plus that same component: the generated catalog must
        # carry the inventory rows AND the Montserrat row (observable
        # output of the exact packaging invocation, not source text), or
        # packaged releases silently lose the font row.
        native = Path(__file__).resolve().parents[1]
        pkg = (native / 'scripts' / 'package-linux.py').read_text()
        cmake = (native / 'CMakeLists.txt').read_text()
        packaged = re.search(r"'--component',\s*'montserrat=([0-9.]+)'", pkg)
        built = re.search(r'--component "montserrat=([0-9.]+)"', cmake)
        assert built is not None, "CMake stopped pinning the montserrat component"
        assert packaged is not None, "package-linux.py lost the montserrat component"
        self.assertEqual(packaged.group(1), built.group(1))
        with tempfile.TemporaryDirectory(prefix='cassi-native-licenses-') as temporary:
            base = Path(temporary)
            inventory = base / 'bundled-libraries.json'
            inventory.write_text(json.dumps({
                'schema': 'native-linux-bundled-licenses-v1',
                'packages': {
                    'icu': {'sourcePackage': 'icu', 'sourceVersion': '76.1-1'},
                },
            }) + '\n', encoding='utf-8')
            catalog = base / 'licenses.json'
            result = subprocess.run(
                [sys.executable, str(native / 'scripts' / 'collect-native-licenses.py'),
                 '--inventory', str(inventory),
                 '--component', 'montserrat=' + packaged.group(1),
                 '--out', str(catalog)],
                capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0,
                'inventory + component must combine: ' + result.stderr)
            rows = json.loads(catalog.read_text(encoding='utf-8'))
            montserrat = [row for row in rows if row['name'] == 'Montserrat']
            self.assertEqual(len(montserrat), 1, rows)
            self.assertEqual(montserrat[0]['version'], packaged.group(1))
            self.assertEqual(montserrat[0]['license'], 'OFL-1.1')
            self.assertTrue(any(row['name'].startswith('ICU') and row['version'] == '76.1-1'
                                for row in rows), rows)

    def test_bundled_font_inventory_records_keep_the_license_guard_consistent(self):
        # CI regression (#1507): collect-linux-licenses.py scanned only ELFs,
        # so packaged bundled-libraries.json lacked the font while the
        # regenerated Licenses catalog carried it, and the post-packaging
        # verify run failed with "License catalog drift: ... unexpected
        # [('Montserrat', '9.000')]". The packaging scanner must be told
        # about the bundled font so inventory and catalog stay equal.
        native = Path(__file__).resolve().parents[1]
        pkg = (native / 'scripts' / 'package-linux.py').read_text()
        cmake = (native / 'CMakeLists.txt').read_text()
        scanned = re.search(r"'--bundled-component',\s*'montserrat=([0-9.]+)'", pkg)
        built = re.search(r'--component "montserrat=([0-9.]+)"', cmake)
        assert built is not None, "CMake stopped pinning the montserrat component"
        assert scanned is not None, "packaging stopped recording the bundled font in the inventory"
        self.assertEqual(scanned.group(1), built.group(1))
        scanner = runpy.run_path(str(native / 'scripts' / 'collect-linux-licenses.py'),
                                 run_name='collect_linux_licenses_under_test')
        records = scanner['bundled_component_records'](['montserrat=' + scanned.group(1)])
        self.assertEqual(records['montserrat']['sourcePackage'], 'montserrat')
        with self.assertRaises(ValueError):
            scanner['bundled_component_records'](['montserrat'])
        with tempfile.TemporaryDirectory(prefix='cassi-license-guard-') as temporary:
            base = Path(temporary)
            packages = {'icu': {'sourcePackage': 'icu', 'sourceVersion': '76.1-1'}}
            packages.update(records)
            inventory = base / 'bundled-libraries.json'
            inventory.write_text(json.dumps({'schema': 'native-linux-bundled-licenses-v1',
                                             'packages': packages}) + '\n', encoding='utf-8')
            catalog = base / 'licenses.json'
            result = subprocess.run(
                [sys.executable, str(native / 'scripts' / 'collect-native-licenses.py'),
                 '--inventory', str(inventory), '--out', str(catalog)],
                capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stderr)
            rows = json.loads(catalog.read_text(encoding='utf-8'))
            self.assertTrue(any(row['name'] == 'Montserrat' and
                                row['version'] == scanned.group(1) for row in rows), rows)
            guard = runpy.run_path(str(native / 'tests' / 'verify-installed-runtime.py'),
                                   run_name='verify_under_test')
            guard['verify_license_catalog'](rows, packages)

    def test_configured_build_version_is_checked_before_install(self):
        script = Path(os.environ.get('NATIVE_PACKAGE_SCRIPT_UNDER_TEST',
            Path(__file__).resolve().parents[1]/'scripts/package-linux.py'))
        with tempfile.TemporaryDirectory(prefix='cassi-native-package-version-') as temporary:
            base = Path(temporary)
            source = base/'source'; source.mkdir()
            (source/'CMakeLists.txt').write_text('project(WorkspaceNative VERSION 0.1.1 LANGUAGES CXX)\n')
            build = base/'build'; build.mkdir()
            (build/'CMakeCache.txt').write_text(f'WorkspaceNative_SOURCE_DIR:STATIC={source}\n'
                'CMAKE_PROJECT_VERSION:STATIC=0.1.0\nCMAKE_BUILD_TYPE:STRING=Release\n')
            tools = base/'tools'; tools.mkdir()
            marker = base/'install-was-called'
            cmake = tools/'cmake'
            cmake.write_text('#!/bin/sh\ntouch "$INSTALL_MARKER"\nexit 99\n')
            cmake.chmod(0o755)
            env = dict(os.environ, PATH=str(tools) + ':' + os.environ['PATH'], INSTALL_MARKER=str(marker))
            result = subprocess.run([sys.executable, str(script), '--build-dir', str(build),
                '--output-dir', str(base/'output'), '--version', '0.1.1'],
                env=env, capture_output=True, text=True, timeout=10)
            self.assertNotEqual(result.returncode, 0)
            self.assertFalse(marker.exists(), 'An old build reached the installer under a newer source version')
            self.assertIn('Configured build version mismatch', result.stderr)


if __name__ == '__main__':
    unittest.main()
