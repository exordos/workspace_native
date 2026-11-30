"""Shadow probe verdict integrity tests (issue #1009).

Brighter-than-backdrop pixels outside the frame must never report
SHADOW PRESENT; a real dark falloff must report SHADOW PRESENT with values
that support the verdict; an ambiguous capture must return INCONCLUSIVE with
a reason and must not count as shadow acceptance. The captures are synthetic
images (no weston needed) shaped exactly like the probe's real scene:
#FAFAFA backdrop, #7F7F7F client rect, bradient 3/30/3 decoration bands.
"""
import importlib.util
import unittest
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent.parent / "scripts" / "weston-shadow-verdict.py"
_spec = importlib.util.spec_from_file_location("weston_shadow_verdict", SCRIPT)
assert _spec is not None and _spec.loader is not None
verdict = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(verdict)

W, H = 1200, 760
BACKDROP = (250, 250, 250)
CLIENT_X0, CLIENT_X1 = 300, 899  # 600 px wide -> effective scale 1.00
CLIENT_Y0, CLIENT_Y1 = 140, 539  # 400 px tall
INK = (239, 239, 239)  # bradient margin ink, distinguishable from backdrop
# Frame edges derived by the analyzer from bradient geometry QMargins(3,30,3,3).
FRAME_L, FRAME_R = CLIENT_X0 - 3, CLIENT_X1 + 3
FRAME_T, FRAME_B = CLIENT_Y0 - 30, CLIENT_Y1 + 3
MID_X = (CLIENT_X0 + CLIENT_X1) // 2
MID_Y = (CLIENT_Y0 + CLIENT_Y1) // 2


class Grid:
    """Duck-typed pixel source shaped like PIL's load() accessor."""

    def __init__(self, w=W, h=H, fill=BACKDROP):
        self.w, self.h = w, h
        self.data = [[fill for _ in range(w)] for _ in range(h)]

    def rect(self, x0, x1, y0, y1, color):
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                self.data[y][x] = color

    def put(self, x, y, color):
        self.data[y][x] = color

    def get(self, x, y):
        return self.data[y][x]

    def analyze(self):
        return verdict.analyze(self.w, self.h, self.get)


def decorated_capture():
    """Synthetic probe capture: client rect + bradient bands, no shadow."""
    grid = Grid()
    grid.rect(CLIENT_X0, CLIENT_X1, CLIENT_Y0, CLIENT_Y1, (127, 127, 127))
    # left/right border bands across the client height plus corners,
    # top title band, bottom border band (3/30/3 device px).
    grid.rect(FRAME_L, CLIENT_X0 - 1, FRAME_T, FRAME_B, INK)
    grid.rect(CLIENT_X1 + 1, FRAME_R, FRAME_T, FRAME_B, INK)
    grid.rect(CLIENT_X0, CLIENT_X1, FRAME_T, CLIENT_Y0 - 1, INK)
    grid.rect(CLIENT_X0, CLIENT_X1, CLIENT_Y1 + 1, FRAME_B, INK)
    return grid


class TestFrameAnchor(unittest.TestCase):
    def test_clean_capture_anchors_frame_and_reports_no_shadow(self):
        rc, lines = decorated_capture().analyze()
        self.assertEqual(rc, 0)
        self.assertTrue(any("frame edges from bradient geometry" in ln
                            for ln in lines), lines)
        self.assertTrue(any(ln.startswith("NO SHADOW") for ln in lines), lines)

    def test_missing_client_rect_fails_the_probe(self):
        rc, lines = Grid().analyze()
        self.assertEqual(rc, 1)
        self.assertIn("PROBE FAILED", lines[0])


class TestBrightPixelsRejected(unittest.TestCase):
    """Issue #1009 actual: #FFFFFF/#FEFEFE above the frame were counted dark."""

    def test_bright_pixels_above_frame_are_not_shadow_present(self):
        grid = decorated_capture()
        # The reproduction shape: nine #FFFFFF and one #FEFEFE immediately
        # above the computed frame edge, every other pixel at backdrop.
        for n in range(1, 10):
            grid.put(MID_X, FRAME_T - n, (255, 255, 255))
        grid.put(MID_X - 2, FRAME_T - 10, (254, 254, 254))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertNotIn("SHADOW PRESENT", text)
        self.assertNotEqual(rc, 0, "brighter pixels must not be a clean verdict")

    def test_ambiguous_capture_reports_reason_and_is_not_acceptance(self):
        grid = decorated_capture()
        for n in range(1, 10):
            grid.put(MID_X, FRAME_T - n, (255, 255, 255))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 3)
        self.assertIn("INCONCLUSIVE", text)
        self.assertIn("brighter", text.lower())
        self.assertIn("no dark falloff", text.lower())

    def test_tolerance_edge_noise_is_no_shadow(self):
        # (250, 250, 247) is outside the per-channel +/-2 backdrop test but
        # far too faint to be shadow falloff; the old verdict counted it dark.
        grid = decorated_capture()
        grid.put(FRAME_L - 1, MID_Y, (250, 250, 247))
        grid.put(MID_X, FRAME_B + 2, (248, 250, 250))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertNotIn("SHADOW PRESENT", text)
        self.assertEqual(rc, 0)


class TestDarkFalloffAccepted(unittest.TestCase):
    def test_dark_falloff_reports_shadow_present_with_values(self):
        grid = decorated_capture()
        # Measured patched-bradient falloff from issue #999 witness.
        for n, v in enumerate((190, 206, 220, 230, 239, 245), start=1):
            grid.put(FRAME_L - n, MID_Y, (v, v, v))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 0)
        shadow_line = next(ln for ln in lines if "SHADOW PRESENT" in ln)
        self.assertIn("6 darkened pixels", shadow_line)
        # The verdict must carry values that support it: per-side count and
        # the strongest luminance drop, plus sample hex codes.
        self.assertIn("left 6 px maxdrop 60", shadow_line)
        self.assertIn("#BEBEBE", shadow_line)

    def test_dark_falloff_note_mentions_bright_contamination(self):
        grid = decorated_capture()
        for n, v in enumerate((190, 206, 220), start=1):
            grid.put(FRAME_L - n, MID_Y, (v, v, v))
        grid.put(MID_X, FRAME_T - 1, (255, 255, 255))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 0)
        self.assertIn("SHADOW PRESENT", text)
        self.assertIn("NOT counted as shadow", text)


class TestLowContrastStockFrame(unittest.TestCase):
    """Issue #1056: the stock light bradient frame (250,249,248) sits within
    two channels of the old #FAFAFA backdrop and was rejected as
    undecorated. The analyzer must measure the backdrop from the capture and
    judge the frame bands against it; the probe fixture now paints a
    distinct backdrop so the stock ink is separable."""

    DISTINCT_BG = (80, 96, 112)  # the #506070 flat.png of the #1056 probe
    STOCK_INK = (250, 249, 248)   # measured stock bradient light frame ink

    def _capture(self, decorated=True):
        grid = Grid(fill=self.DISTINCT_BG)
        grid.rect(CLIENT_X0, CLIENT_X1, CLIENT_Y0, CLIENT_Y1, (127, 127, 127))
        if decorated:
            grid.rect(FRAME_L, CLIENT_X0 - 1, FRAME_T, FRAME_B, self.STOCK_INK)
            grid.rect(CLIENT_X1 + 1, FRAME_R, FRAME_T, FRAME_B, self.STOCK_INK)
            grid.rect(CLIENT_X0, CLIENT_X1, FRAME_T, CLIENT_Y0 - 1, self.STOCK_INK)
            grid.rect(CLIENT_X0, CLIENT_X1, CLIENT_Y1 + 1, FRAME_B, self.STOCK_INK)
        return grid

    def test_stock_low_contrast_frame_reaches_sampling(self):
        rc, lines = self._capture().analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 0, text)
        self.assertIn("frame edges from bradient geometry", text)
        self.assertIn("NO SHADOW", text)
        # The verdict must name the backdrop it actually measured.
        self.assertIn("506070", text)

    def test_undecorated_input_still_fails_the_anchor(self):
        rc, lines = self._capture(decorated=False).analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 1, text)
        self.assertIn("PROBE FAILED", text)
        self.assertNotIn("SHADOW PRESENT", text)

    def test_dark_falloff_measured_against_sampled_backdrop(self):
        grid = self._capture()
        # A falloff that darkens the measured backdrop by 10 luminance.
        for n, v in enumerate((-10, -8, -6, -4), start=1):
            grid.put(FRAME_L - n, MID_Y,
                     (self.DISTINCT_BG[0] + v, self.DISTINCT_BG[1] + v,
                      self.DISTINCT_BG[2] + v))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 0, text)
        self.assertIn("SHADOW PRESENT", text)

    def test_bright_only_contamination_over_sampled_backdrop_inconclusive(self):
        grid = self._capture()
        # Brighter than the sampled backdrop, no darkening anywhere: still
        # must never become a positive shadow verdict (acceptance item 3).
        for n in range(1, 5):
            grid.put(FRAME_L - n, MID_Y,
                     (self.DISTINCT_BG[0] + 10, self.DISTINCT_BG[1] + 10,
                      self.DISTINCT_BG[2] + 10))
        rc, lines = grid.analyze()
        text = "\n".join(lines)
        self.assertEqual(rc, 3, text)
        self.assertIn("INCONCLUSIVE", text)


if __name__ == "__main__":
    unittest.main()
