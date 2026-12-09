#!/usr/bin/env python3
"""Cover the #1442 mail preset compile channel (cmake/MailPresets.cmake).

A quoted compile definition cannot carry JSON that contains its own double
quotes (exo-review finding 4859049313), so the JSON now embeds through a
generated raw-string-literal header. This check configures the generator with
a realistic quoted JSON (the exact shape that used to break the build),
compiles the generated header with the host C++ compiler, and proves the
macro round-trips the JSON byte-exactly - plus the empty-configuration and
delimiter-collision cases.
"""

import argparse
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.abspath(__file__))
NATIVE = os.path.dirname(ROOT)
GENERATOR = os.path.join(NATIVE, "cmake", "MailPresets.cmake")
TEMPLATE = os.path.join(NATIVE, "resources", "mail-presets-json.h.in")

MAIN = """
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include "native_mail_presets_json.h"
int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    std::ifstream expected(argv[1]);
    const std::string want((std::istreambuf_iterator<char>(expected)),
                            std::istreambuf_iterator<char>());
    const std::string got(WORKSPACE_NATIVE_MAIL_PRESETS_JSON);
    if (got != want) {
        std::fprintf(stderr, "roundtrip mismatch: got %zu bytes, want %zu\\n",
                     got.size(), want.size());
        return 1;
    }
    return 0;
}
"""

SAMPLE = '[{"name":"Fastmail","domain":"fastmail.com","imap":"imap.fastmail.com","smtp":"smtp.fastmail.com"}]'


def run(cmd, **kwargs):
    return subprocess.run(cmd, capture_output=True, text=True, **kwargs)


def generate(work, presets):
    out = os.path.join(work, "gen", "native_mail_presets_json.h")
    result = run([
        "cmake",
        "-DWORKSPACE_NATIVE_MAIL_PRESETS=" + presets,
        "-DWORKSPACE_NATIVE_MAIL_PRESETS_TEMPLATE=" + TEMPLATE,
        "-DWORKSPACE_NATIVE_MAIL_PRESETS_OUTPUT=" + out,
        "-P", GENERATOR,
    ])
    return result, out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("-v", "--verbose", action="store_true")
    parser.add_argument("-f", "--fail-fast", action="store_true")
    parser.parse_args()

    cxx = os.environ.get("CXX", "c++")
    failures = []
    with tempfile.TemporaryDirectory() as work:
        # 1) Realistic quoted JSON compiles and round-trips exactly.
        result, header = generate(work, SAMPLE)
        if result.returncode != 0:
            failures.append("generator rejected a valid JSON preset: " + result.stderr.strip())
        else:
            expected = os.path.join(work, "expected.json")
            with open(expected, "w") as handle:
                handle.write(SAMPLE)
            source = os.path.join(work, "main.cpp")
            with open(source, "w") as handle:
                handle.write(MAIN)
            binary = os.path.join(work, "roundtrip")
            compiled = run([cxx, "-std=c++17", "-I", os.path.dirname(header), source, "-o", binary])
            if compiled.returncode != 0:
                failures.append("generated header did not compile:\n" + compiled.stderr)
            else:
                executed = run([binary, expected])
                if executed.returncode != 0:
                    failures.append("generated macro lost the JSON: " + executed.stderr.strip())

        # 2) The empty configuration keeps the custom-only literal.
        result, header = generate(work, "")
        if result.returncode != 0:
            failures.append("generator rejected the empty configuration: " + result.stderr.strip())
        else:
            with open(header) as handle:
                body = handle.read()
            if '#define WORKSPACE_NATIVE_MAIL_PRESETS_JSON ""' not in body:
                failures.append("empty configuration must yield the empty string literal")

        # 3) A raw-literal closing sequence fails closed at configure time:
        # a JSON string value ending in )WNPRES carries the closing quote.
        result, _ = generate(work, '[{"x":"a)WNPRES"}]')
        if result.returncode == 0:
            failures.append("raw-string closing sequence must be a FATAL_ERROR")

        # 4) The delimiter opener alone is safe: )WNPRES( does not close the
        # raw literal, so such input must be accepted and round-trip.
        opener = '[{"x":")WNPRES("}]'
        result, header = generate(work, opener)
        if result.returncode != 0:
            failures.append("generator rejected input that only opens the delimiter: "
                            + result.stderr.strip())
        else:
            expected = os.path.join(work, "expected-opener.json")
            with open(expected, "w") as handle:
                handle.write(opener)
            source = os.path.join(work, "main_opener.cpp")
            with open(source, "w") as handle:
                handle.write(MAIN)
            binary = os.path.join(work, "roundtrip_opener")
            compiled = run([cxx, "-std=c++17", "-I", os.path.dirname(header), source, "-o", binary])
            if compiled.returncode != 0:
                failures.append("delimiter-opener header did not compile:\n" + compiled.stderr)
            else:
                executed = run([binary, expected])
                if executed.returncode != 0:
                    failures.append("delimiter-opener macro lost the JSON: " + executed.stderr.strip())

    if failures:
        for failure in failures:
            print("FAIL: " + failure)
        return 1
    print("mail-presets channel: quoted JSON embeds, empty stays empty, delimiter fails closed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
