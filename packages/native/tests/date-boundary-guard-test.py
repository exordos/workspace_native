#!/usr/bin/env python3
"""Static guard: no future-dated ISO-8601 timestamp literals in test sources.

Motivation (#1546, recurred as #1539): a hardcoded deadline literal such as
`closes_at = "2026-12-12T09:00:00Z"` silently turns into a deterministic red
the moment the clock passes it, freezing the merge queue and the release on
every open head at the same minute. The sanctioned pattern is to derive such
instants at runtime (precedent: pollFixtureDeadline() in
native-controller-polls-test.cpp, fix #1540), so a pinned future timestamp in
a test source is always a latent date-bomb.

Rules (pure static text scan, no build, no network - seconds):
- scan every .cpp/.h under packages/native/tests for ISO-8601 timestamp
  literals whose date is beyond a rolling horizon (now + 90 days);
- literals at or before the horizon are fine (intentional past round-trip
  fixtures and in-range instants never expire unexpectedly: they pass while
  they are meaningful and fail loudly before becoming silently stale... they
  simply stay allowed by design);
- an intentional pinned far-future fixture (an upper-bound sentinel that is
  deliberately unreachable) is allowed with an inline
  `date-guard: allow <reason>` marker on the same line.

Run:  python3 date-boundary-guard-test.py -vf   (same shape as the other
tooling checks wired into the linux-release workflow step).
"""

import re
import sys
import tempfile
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
HORIZON_DAYS = 90
SUPPRESS_MARKER = "date-guard: allow"

ISO_PATTERN = re.compile(
    r"\b(20\d{2})-(0[1-9]|1[0-2])-(0[1-9]|[12]\d|3[0-1])"
    r"T([01]\d|2[0-3]):[0-5]\d(?::[0-5]\d)?(?:\.\d+)?"
    r"(Z|[+-](?:[01]\d|2[0-3]):?[0-5]\d)?\b"
)

SOURCE_GLOBS = ("*.cpp", "*.h", "*.hpp")


def scan_line(line):
    """Yield (literal, year, month, day) ISO timestamp matches on one line."""
    for m in ISO_PATTERN.finditer(line):
        yield m.group(0), int(m.group(1)), int(m.group(2)), int(m.group(3))


def find_violations(root, now, horizon_days=HORIZON_DAYS):
    """Return ['path:line: literal (reason)', ...] for future-dated literals."""
    horizon = now + timedelta(days=horizon_days)
    violations = []
    files = sorted(p for glob in SOURCE_GLOBS for p in root.rglob(glob))
    for path in files:
        try:
            text = path.read_text(encoding="utf-8")
        except (UnicodeDecodeError, OSError):
            continue
        for lineno, line in enumerate(text.splitlines(), start=1):
            if SUPPRESS_MARKER in line:
                continue
            for literal, year, month, day in scan_line(line):
                try:
                    stamp = datetime(year, month, day, tzinfo=timezone.utc)
                except ValueError:
                    continue  # not a real calendar date; not our problem
                if stamp > horizon:
                    violations.append(
                        "%s:%d: %s - beyond the now+%dd horizon; derive the "
                        "instant at runtime (see pollFixtureDeadline(), #1540) "
                        "or mark an intentional pinned sentinel with "
                        "'// %s <reason>'"
                        % (path.relative_to(root.parent), lineno, literal,
                           horizon_days, SUPPRESS_MARKER)
                    )
    return violations


class TestDateBoundaryGuard(unittest.TestCase):
    def setUp(self):
        self.now = datetime(2026, 6, 1, 12, 0, 0, tzinfo=timezone.utc)

    def _scan(self, content):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "tests"
            root.mkdir()
            (root / "sample-test.cpp").write_text(content, encoding="utf-8")
            return find_violations(root, self.now)

    def test_past_literal_is_allowed(self):
        self.assertEqual(
            self._scan('const auto s = "2026-01-02T10:00:00Z";\n'), [])

    def test_within_horizon_is_allowed(self):
        self.assertEqual(
            self._scan('const auto s = "2026-07-31T23:59:59Z";\n'), [])

    def test_beyond_horizon_is_flagged(self):
        hits = self._scan('payload["closes_at"] = "2026-12-12T09:00:00Z";\n')
        self.assertEqual(len(hits), 1)
        self.assertIn("2026-12-12T09:00:00Z", hits[0])
        self.assertIn("pollFixtureDeadline", hits[0])

    def test_suppression_marker_allows(self):
        self.assertEqual(
            self._scan('const auto s = "2099-01-01T00:00:00Z"; '
                       "// date-guard: allow upper-bound sentinel\n"), [])

    def test_date_only_is_not_matched(self):
        # Bare dates (no T-time) are not ISO timestamp literals: message
        # timestamps, dates in comments and bucket names stay untouched.
        self.assertEqual(self._scan('name = "run-2027-05-05";\n'), [])

    def test_offset_forms_are_matched(self):
        self.assertEqual(len(self._scan('auto a = "2027-05-05T10:00:00+03:00";\n')), 1)
        self.assertEqual(len(self._scan('auto a = "2027-05-05T10:00+0300";\n')), 1)

    def test_calendar_invalid_literal_is_ignored(self):
        self.assertEqual(self._scan('auto a = "2027-02-30T10:00:00Z";\n'), [])

    def test_repository_sources_are_clean(self):
        """The tree itself must be free of undeclared future-dated literals."""
        violations = find_violations(TESTS_DIR, datetime.now(timezone.utc))
        self.assertEqual(
            violations, [], "future-dated timestamp literals found:\n"
            + "\n".join(violations))


if __name__ == "__main__":
    unittest.main()
