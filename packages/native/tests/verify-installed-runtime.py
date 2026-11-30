"""Check the deployed runtime, not the developer Qt installation.

Run after cmake --install, passing the staging directory. This check does not
claim runtime or operating-system acceptance; the visible installed app must
also be exercised on each supported operating system.
"""

import json
import argparse
import configparser
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile


MODULES = (
    "QtQuick", "QtQuick/Controls", "QtQuick/Controls/Basic", "QtQuick/Templates",
    "QtQuick/Layouts", "QtQuick/Dialogs", "QtQuick/Dialogs/quickimpl", "QtQuick/Effects", "QtQuick/Shapes",
    "Qt/labs/folderlistmodel", "QtQml/WorkerScript",
)


def require_heif_codec_files(prefix, elf_package):
    # HEIC previews (#638): libheif, the libde265 runtime library and the
    # dlopen'd plugin tree must ship inside the package - the installed
    # runtime probe additionally decodes a HEVC fixture through them. These
    # are Linux ELF artifacts: Windows and macOS builds intentionally lack
    # libheif, so their unpacked verification must not demand them (#670
    # review finding: the shared unpacked check required Linux .so files for
    # Windows executables).
    if not elf_package:
        return
    for pattern, what in (("libheif.so.*", "libheif"),
                          ("libde265.so.0*", "libde265"),
                          ("libheif-libde265.so", "libheif libde265 plugin")):
        assert list(prefix.rglob(pattern)), f"Missing bundled {what} (HEIC previews #638)"


def require_webengine_runtime_files(prefix, qml):
    # Call WebEngine runtime (#728): the embed is loaded lazily, so the Qt
    # deploy tooling ships none of it; the packaging installs the QML modules,
    # helper process and .pak trees by hand and every part must be present.
    process = list(prefix.glob("libexec/QtWebEngineProcess")) + list(prefix.rglob("QtWebEngineProcess"))
    assert process, "Missing bundled QtWebEngineProcess (call runtime #728)"
    assert os.access(process[0], os.X_OK), "Bundled QtWebEngineProcess is not executable"
    for module in ("QtWebEngine", "QtWebChannel"):
        assert (qml/module/"qmldir").is_file(), f"Missing bundled WebEngine QML module: {module}"
    assert list((prefix/"share/qt-webengine/resources").glob("qtwebengine_resources*.pak")), \
        "Missing bundled WebEngine resource packs (call runtime #728)"
    assert (prefix/"share/qt-webengine/resources/v8_context_snapshot.bin").is_file(), \
        "Missing bundled V8 startup snapshot v8_context_snapshot.bin (call renderer #804)"
    assert list((prefix/"share/qt-webengine/locales").glob("*.pak")), \
        "Missing bundled WebEngine locale packs (call runtime #728)"
    # Every WebEngine SONAME the loader searches for must resolve inside the
    # package. A SONAME symlink that names itself (or otherwise dangles) reads
    # as present to glob-based checks but cannot be loaded by the call runtime.
    for soname in ("libQt6WebEngineCore.so.6", "libQt6WebEngineQuick.so.6",
                   "libQt6WebEngineQuickDelegatesQml.so.6", "libQt6WebChannel.so.6",
                   "libQt6WebChannelQuick.so.6", "libQt6Positioning.so.6"):
        found = list(prefix.glob(f"lib/{soname}")) + list(prefix.glob(f"lib/*/{soname}"))
        assert found, f"Missing WebEngine runtime SONAME link: {soname}"
        assert any(link.is_file() for link in found), \
            f"WebEngine SONAME link does not resolve (broken or self-referential): {soname}"


def verify(prefix, pid=None):
    prefix = prefix.resolve(strict=True)
    bundles = list(prefix.glob("*.app/Contents"))
    if bundles:
        assert len(bundles) == 1, "Expected a single application bundle"
        contents = bundles[0]
        assert (contents/"MacOS/workspace-native").is_file(), "Missing app executable"
        qml = contents/"Resources/qml"
        plugins = contents/"PlugIns"
    else:
        binary = prefix/"bin/workspace-native"
        if not binary.is_file():
            binary = prefix/"bin/workspace-native.exe"
        assert binary.is_file(), "Missing installed executable"
        conf = binary.parent/"qt.conf"
        assert conf.is_file(), "Missing installed qt.conf"
        config = configparser.ConfigParser()
        config.read(conf, encoding="utf-8")
        assert config.has_section("Paths"), "Missing qt.conf Paths section"
        paths = config["Paths"]
        runtime_prefix = (binary.parent/paths.get("Prefix", "..")).resolve()
        assert runtime_prefix.is_relative_to(prefix), "Runtime prefix escapes package"
        qml = runtime_prefix/paths.get("QmlImports", "qml")
        plugins = runtime_prefix/paths.get("Plugins", "plugins")
    for location in (qml, plugins):
        assert location.resolve().is_relative_to(prefix), "Runtime path escapes package"
    for module in MODULES:
        directory = qml/module
        qmldir = directory/"qmldir"
        assert qmldir.is_file(), f"Missing deployed QML module: {module}"
        text = qmldir.read_text(encoding="utf-8")
        declared = re.search(r"^module\s+(\S+)", text, re.MULTILINE)
        assert declared and declared[1] == module.replace("/", "."), f"Wrong module: {module}"
        for plugin in re.findall(r"^(?:optional\s+)?plugin\s+(\S+)", text, re.MULTILINE):
            files = list(directory.glob(f"*{plugin}*.so*")) + list(directory.glob(f"*{plugin}*.dll"))
            files += list(directory.glob(f"*{plugin}*.dylib")) + list(plugins.glob(f"*{plugin}*.dylib"))
            assert files, f"Missing deployed QML plugin: {plugin}"
            assert all(file.resolve().is_relative_to(prefix) for file in files), "Plugin symlink escapes package"
    platform_plugins = plugins/"platforms"
    assert platform_plugins.is_dir() and any(platform_plugins.iterdir()), "Missing platform plugin"
    sqlite_plugins = list((plugins/"sqldrivers").glob("*qsqlite*.so*"))
    sqlite_plugins += list((plugins/"sqldrivers").glob("*qsqlite*.dll"))
    sqlite_plugins += list((plugins/"sqldrivers").glob("*qsqlite*.dylib"))
    assert sqlite_plugins, "Missing deployed SQLite cache driver"
    assert all(file.resolve().is_relative_to(prefix) for file in sqlite_plugins), "SQLite driver escapes package"
    executable_magic = b""
    if not bundles:
        with binary.open("rb") as executable:
            executable_magic = executable.read(4)
    require_heif_codec_files(prefix, not bundles and executable_magic == b"\x7fELF")
    if executable_magic == b"\x7fELF":
        require_webengine_runtime_files(prefix, qml)
        translations = runtime_prefix/paths.get("Translations", "translations")
        assert translations.resolve().is_relative_to(prefix), "Translations path escapes package"
        assert (translations/"qt_ru.qm").is_file(), "Missing deployed Qt Russian catalog at configured runtime path"
        for relative in ("platforms/*qxcb*.so*", "platforms/*qwayland*.so*",
                         "wayland-shell-integration/*xdg-shell*.so*",
                         "wayland-graphics-integration-client/*wayland-egl*.so*"):
            files = list(plugins.glob(relative))
            assert files, f"Missing deployed Linux display plugin: {relative}"
            assert all(file.resolve().is_relative_to(prefix) for file in files), "Display plugin symlink escapes package"
        for relative in ("imageformats/libqsvg.so*", "iconengines/libqsvgicon.so*"):
            files = [file for file in plugins.glob(relative) if file.is_file()]
            assert files, f"Missing deployed SVG plugin: {relative}"
            assert all(file.resolve().is_relative_to(prefix) for file in files), "SVG plugin symlink escapes package"
        for name in ("libmd4c", "libmd4c-html", "libcrypto", "libssl"):
            libraries = list(prefix.glob(f"lib*/{name}.so*"))
            libraries += list(prefix.glob(f"lib*/*/{name}.so*"))
            assert libraries, f"Missing deployed native dependency: {name}"
            assert all(file.resolve().is_relative_to(prefix) for file in libraries), "Native library symlink escapes package"
        needed = subprocess.run(["patchelf", "--print-needed", str(binary)], check=True,
                                capture_output=True, text=True).stdout.splitlines()
        assert any(name.startswith("libssl.so.") for name in needed), "Application must directly bind its bundled SSL runtime"
    assert list(prefix.glob("**/doc/workspace-native-preview/md4c.LICENSE")), "Missing Markdown parser license"
    assert list(prefix.glob("**/doc/workspace-native-preview/openssl.LICENSE")), "Missing OpenSSL license"
    print(f"Installed runtime check passed: {len(MODULES)} QML modules, their plugins, qt.conf, platform, SQLite and Markdown dependencies")
    if pid is not None:
        assert sys.platform.startswith("linux"), "Process mapping check requires Linux"
        process = Path(f"/proc/{pid}")
        assert (process/"exe").resolve().is_relative_to(prefix), "Process is not the installed application"
        maps = (process/"maps").read_text(encoding="utf-8")
        libraries = {line.split()[-1] for line in maps.splitlines()
                     if "/libQt6" in line or "/qt6/qml/" in line or "/qt6/plugins/" in line
                     or "/libqt6keychain" in line or "/libmd4c" in line
                     or "/libcrypto.so" in line or "/libssl.so" in line}
        assert len(libraries) >= 10, "Expected the visible application's Qt runtime to be loaded"
        for name in ("libmd4c.so", "libmd4c-html.so"):
            assert any(Path(path).name.startswith(name) for path in libraries), f"Markdown parser was not loaded: {name}"
        external = [path for path in libraries if not Path(path).resolve().is_relative_to(prefix)]
        assert not external, "Application loaded runtime libraries outside the package: " + ", ".join(sorted(external))
        print(f"Process mapping check passed: {len(libraries)} Qt/keychain/QML/plugin/Markdown libraries inside package")


def verify_license_catalog(rows, packages):
    script = Path(__file__).resolve().parents[1] / "scripts/collect-native-licenses.py"
    names = {source: metadata[0] for source, metadata in runpy.run_path(str(script))["COMPONENTS"].items()}
    expected = {(names.get(row["sourcePackage"], row["sourcePackage"]), row["sourceVersion"]) for row in packages.values()}
    displayed = {(row["name"], row["version"]) for row in rows}
    assert len(displayed) == len(rows), "Duplicate packaged license rows"
    assert expected == displayed, f"License catalog drift: missing {sorted(expected - displayed)}, unexpected {sorted(displayed - expected)}"


def probe_runtime(prefix, executable):
    """Run synthetic crypto/TLS operations with the installed runtime; no network."""
    assert sys.platform.startswith("linux"), "The runtime probe currently checks Linux mappings"
    binary_directory = prefix.resolve(strict=True)/"bin"
    descriptor, temporary = tempfile.mkstemp(prefix=".cassi-runtime-probe-", dir=binary_directory)
    os.close(descriptor)
    temporary = Path(temporary)
    try:
        shutil.copy2(executable, temporary)
        subprocess.run(["patchelf", "--set-rpath", "$ORIGIN/../lib", str(temporary)], check=True,
                       capture_output=True, text=True)
        result = subprocess.run([str(temporary)], capture_output=True, text=True, timeout=15)
        assert result.returncode == 0, f"Installed crypto/TLS runtime probe failed ({result.returncode}) {result.stdout[:500]}"
        report = json.loads(result.stdout)
        assert report.get("webEngineImport"), f"WebEngine QML import failed in installed runtime: {report.get('webEngineError')}"
        notices = prefix / "share/doc/workspace-native-preview/third-party"
        packages = json.loads((notices / "bundled-libraries.json").read_text())["packages"]
        rows = report.pop("displayedLicenses")
        verify_license_catalog(rows, packages)
        print(json.dumps(report), f"Verified {len(rows)} packaged license rows")
    finally:
        temporary.unlink(missing_ok=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("prefix", type=Path)
    parser.add_argument("--pid", type=int, help="Also verify a running installed Linux app uses packaged Qt")
    parser.add_argument("--probe", type=Path, help="Temporarily run the built native-runtime-probe inside Linux staging")
    args = parser.parse_args()
    try:
        verify(args.prefix, args.pid)
        if args.probe is not None:
            probe_runtime(args.prefix, args.probe)
    except (AssertionError, OSError, configparser.Error, subprocess.SubprocessError) as error:
        print(f"Installed runtime check failed: {error}", file=sys.stderr)
        sys.exit(1)
