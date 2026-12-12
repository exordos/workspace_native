#!/usr/bin/env python3
"""Sync generated release notes into a published GitHub release body (#1534).

The publish step's reuse branch must keep the generated notes in sync without
erasing anything else in the body: a maintainer's edits and the
marker-delimited macOS-assets status note written by macos-assets-note.py
live next to the generated section. The generated section is therefore
delimited by its own marker pair (same house pattern as macos-assets-note.py)
and only the inside of that pair is replaced.

Usage:
    release-body-sync.py wrap --generated GEN --out OUT
    release-body-sync.py sync --existing EXISTING --generated GEN --out OUT

`wrap` writes the marker block around the generated notes; the create path
uses it so a later reuse can splice surgically.

`sync` prints one verdict and (unless it is `preserved`) writes the body to
pass to `gh release edit` under --out:
- written:   the existing body was empty; OUT is the wrapped generated notes.
- replaced:  a marker block was found; its inside now holds the generated
             notes and everything outside the markers is preserved verbatim.
- unchanged: the marker block already holds exactly the generated notes.
- preserved: the body has content but no complete marker block (manual notes
             or a legacy pre-marker release). Its boundaries are unknown, so
             it is never overwritten and OUT is not written.
Exit code is 0 in every case; the verdict drives the caller.
"""

import argparse
import sys
from pathlib import Path

MARKER_START = "<!-- workspace-native-generated-notes:start -->"
MARKER_END = "<!-- workspace-native-generated-notes:end -->"


def wrap(generated):
    """The generated notes as a marker-delimited block."""
    return MARKER_START + "\n" + generated.strip("\n") + "\n" + MARKER_END + "\n"


def sync_body(existing, generated):
    """Return (verdict, body) with the verdicts of the module docstring."""
    if not existing.strip():
        return "written", wrap(generated)
    if (
        MARKER_START in existing
        and MARKER_END in existing
        and existing.index(MARKER_START) < existing.index(MARKER_END)
    ):
        start = existing.index(MARKER_START)
        end = existing.index(MARKER_END, start) + len(MARKER_END)
        new_block = wrap(generated).rstrip("\n")
        new_body = existing[:start] + new_block + existing[end:]
        if new_body == existing:
            return "unchanged", existing
        return "replaced", new_body
    # No complete marker block: the body is entirely external content. Never
    # overwrite text whose generated/external boundary is unknown.
    return "preserved", existing


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("mode", choices=("wrap", "sync"))
    parser.add_argument("--existing", help="current release body file (sync)")
    parser.add_argument("--generated", required=True, help="generated notes file")
    parser.add_argument("--out", required=True, help="result body file")
    args = parser.parse_args(argv)
    generated = Path(args.generated).read_text(encoding="utf-8")
    if args.mode == "wrap":
        Path(args.out).write_text(wrap(generated), encoding="utf-8")
        print("wrapped")
        return 0
    if not args.existing:
        parser.error("sync requires --existing")
    existing = Path(args.existing).read_text(encoding="utf-8")
    verdict, body = sync_body(existing, generated)
    if verdict != "preserved":
        Path(args.out).write_text(body, encoding="utf-8")
    print(verdict)
    return 0


if __name__ == "__main__":
    sys.exit(main())
