#!/usr/bin/env python3
"""Manage the missing-macOS-assets note inside a published GitHub release body.

The note must be appended to the CURRENT
release body instead of replacing it with a regenerated one (manual edits
made while the macOS leg was running must survive), adding must be idempotent,
and a later successful attach run must take the note back off. The note is
delimited by marker comments so add and remove are both idempotent.

Usage:
    macos-assets-note.py add    --file release-body.md
    macos-assets-note.py remove --file release-body.md

Prints "changed" or "unchanged"; the file is rewritten only when changed.
"""

import argparse
import sys
from pathlib import Path

MARKER_START = "<!-- macos-assets-missing:start -->"
MARKER_END = "<!-- macos-assets-missing:end -->"
NOTE = ("**Note:** macOS assets are not available for this version - the "
        "signing or verification leg did not complete. macOS users: install "
        "the newest release that carries macOS assets from "
        "<https://github.com/exordos/workspace_native/releases> manually "
        "once its assets appear - the in-app updater does not deliver "
        "macOS builds. Once the cause is "
        "resolved, re-run the failed jobs of this tag's workflow run (not "
        "the whole run: the release already exists, so a full re-run would "
        "fail at its publish step); the assets then attach to this release.")


def _block():
    return MARKER_START + "\n" + NOTE + "\n" + MARKER_END


def remove_note(body):
    """Strip every marker-delimited note block. Returns (text, changed)."""
    text = body
    while MARKER_START in text:
        start = text.index(MARKER_START)
        end = text.index(MARKER_END, start) if MARKER_END in text[start:] else -1
        if end < 0:
            break
        end += len(MARKER_END)
        prefix = text[:start].rstrip("\n")
        suffix = text[end:].lstrip("\n")
        text = prefix + ("\n\n" + suffix if suffix else "\n")
    return text, text != body


def add_note(body):
    """Idempotently append the note block after the existing body."""
    stripped, _ = remove_note(body)
    text = stripped.rstrip("\n") + "\n\n" + _block() + "\n"
    return text, text != body


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("action", choices=("add", "remove"))
    parser.add_argument("--file", required=True, type=Path,
                        help="file holding the current release body")
    args = parser.parse_args(argv)
    body = args.file.read_text(encoding="utf-8")
    text, changed = add_note(body) if args.action == "add" else remove_note(body)
    if changed:
        args.file.write_text(text, encoding="utf-8")
    print("changed" if changed else "unchanged")
    return 0


if __name__ == "__main__":
    sys.exit(main())
