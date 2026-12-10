# Native desktop window shadow (issue #856)

Status: audit complete for Linux Wayland and Linux X11; implementation split
into tracked subtasks. This document is the design oracle for all #856 work.

## Problem

A restored Workspace Native window shows no outer shadow on GNOME Wayland, so
it reads as flat against light neighbours. The Electron reference shows a soft
shadow (measured in #856: 8 px outside the frame `#E2E2E2` left / `#D4D4D4`
bottom over a `#FAFAFA` backdrop, where Native measured the plain `#FAFAFA`).

## Who paints the shadow, per platform

- **Linux X11.** The window uses server-side decorations: the window manager
  draws the frame and composites the shadow. The application surface stops at
  the client area, so no application code can add or remove the shadow.
  GNOME/Xorg (Mutter) draws shadows for every decorated window; a bare
  openbox session without a compositor draws none, for Electron identically.
  Outcome: no application-side action exists on X11.
- **Linux Wayland (GNOME).** mutter does not implement `xdg-decoration`; Qt
  6.10 falls back to a client-side decoration. The one actually painted is
  the **bradient decoration built into Qt base** (qtbase
  `src/plugins/platforms/wayland/plugins/decorations/bradient/`, shipped by
  Ubuntu 26.04 as `wayland-decoration-client/libbradient.so` alongside the
  older qtwayland adwaita plugin, which is not selected). This is the only
  platform where a fix has an application surface to live on — see root cause.
- **Windows / macOS.** Native decorations own the shadow. To be checked on
  real hardware (subtask C); Electron relies on the same OS shadows there.

## Reproduction on this host (Qt 6.10.2, nested weston)

`scripts/weston-shadow-probe.sh` starts weston 14 (X11 backend) with a flat
`#506070` output background (issue #1056: distinct from the stock light
bradient ink; the verdict script measures the backdrop from the capture
instead of assuming a fixed colour), runs a decorated Qt Quick window whose client is
painted `#7F7F7F` (the anchor that pins the client rect and, from it, the
decoration frame edges regardless of palette), captures the weston output
window, and samples pixels 1..16 px outside the frame.

Historic measurement (2026-11-29, against the pre-#1056 fixture, which still
used a fixed `#FAFAFA` backdrop):

| Sample, N px outside the frame | Backdrop | Native probe |
| --- | --- | --- |
| Left edge, 1..16 px | `#FAFAFA` | `#FAFAFA` (no falloff) |
| Bottom edge, 1..16 px | `#FAFAFA` | `#FAFAFA` (no falloff) |

After the #1056 fixture swap the probe re-ran on 2026-11-30 against the
`#506070` backdrop with the measured classification: the client rect anchored
at x 130..729, y 108..507, and every outside-frame sample matched the
measured backdrop — verdict `NO SHADOW` (exit 0). Same conclusion, new
fixture.

The decoration that was painted is the Qt base bradient fallback: a 30 px
palette-tinted titlebar (measured `#2A2A2A` under the gtk3 dark hint,
`#EFEFEF` under a neutral environment), centered title, right-side buttons,
rounded top corners, and 3 px frame borders — exactly the geometry its
`margins()` returns (see root cause). The captured surface spans
client + 3 px border + 30 px titlebar only — there is not even shadow padding
around the frame. This reproduces #856 with the same Qt series the Linux
package ships.

The earlier version of this audit attributed the painting to the qtwayland
adwaita plugin and a 40 px titlebar; that was wrong. The adwaita plugin is
shipped on this distro but not selected, and the probe sampler it was based on
anchored the frame on "outermost non-background pixels", which a shadow (or
the host weston caption band) silently corrupts. The sampler now anchors on
the grey client rect; both baseline runs above re-measured green on 2026-11-29.

## Root cause (Qt upstream)

`qt/qtbase` `src/plugins/platforms/wayland/plugins/decorations/bradient/main.cpp`
(dev branch, same code line Ubuntu 6.10.2 builds):

- `main.cpp:95-99` — `margins(ShadowsOnly)` returns an empty `QMargins()` and
  `margins(Full)` returns `QMargins(3, 30, 3, 3)`: the decoration reserves no
  shadow margin at all and nothing in `paint()` draws a shadow. (For
  reference the older qtwayland adwaita plugin is in the same state —
  `qwaylandadwaitadecoration_p.h` carries `// TODO: Implement shadows` — but
  it is not the decoration Qt 6.10 selects here.)

So the missing shadow is a Qt gap, not an application choice. There is no
application API to paint into the decoration margin of a decorated top-level.

## Decision

Rejected for the main window: switching to `Qt::FramelessWindowHint` with an
application-drawn shadow. It would drop the platform-standard decoration on
every platform (design rule: keep platform decorations; #720/#766 fixed the
opposite direction), resize/magnify/snap behaviour, and focus treatment, to
fix a cosmetic gap.

Accepted plan, split into subtasks:

1. **Subtask B (P2).** Implement the shadow in the Qt base bradient
   decoration: give `margins(ShadowsOnly)` real shadow margins and paint a
   blurred rounded-rect drop shadow (alpha-scaled dark colour, focus fade),
   verify with `scripts/weston-shadow-probe.sh` (falloff must appear outside
   the frame and follow focus), submit upstream to qt/qtbase (wayland
   decorations) and track the distro package update. Until upstream lands,
   keep the plugin as shipped by the distro — do not bundle a patched copy.
   Status 2026-11-29: prototype exists on the fork branch
   `bradient-shadows-856` (`bradient: paint a drop shadow under the decorated
   frame`): real `ShadowsOnly` margins (suppressed for maximized/tiled
   windows) plus a cached, 3x-box-blurred rounded-frame shadow punched out
   with SourceOut. Probe with `QT_PLUGIN_PATH` pointed at the patched build
   reports `SHADOW PRESENT` on all four sides (first darkened pixel `#C9C9CA`
   1 px outside the frame, ~15 px falloff); the unpatched system plugin
   still reports `NO SHADOW`. Upstream submission is the open step.
2. **Subtask C (P3).** Record the Windows and macOS outcomes on real
   hardware per the #856 acceptance list.
3. **X11 (closed by this audit).** Verified on this host: application surface
   is client-only, WM owns the shadow, Electron behaves identically. No
   change.

## Acceptance mapping

- GNOME Wayland: subtask B verdict via the probe harness + a compositor
  capture over light and dark windows on real GNOME (the issue's method);
  focus change must move the shadow treatment.
- X11: recorded above; re-measure only if the app ever stops using platform
  decorations.
- Windows/macOS: subtask C.

## Decoration selection observation (2026-11-29 implementer tick)

With `QT_WAYLAND_DECORATION` unset, this host's probe environment resolved the
decoration key to the qtwayland **adwaita** plugin (QT_DEBUG_PLUGINS trace:
`wayland-decoration-client/libadwaita.so` loaded), not bradient - its 40 px
titlebar ink extends 8 px above the 30 px frame top the sampler derives,
producing a 10-pixel false `SHADOW PRESENT` on an UNPATCHED system build.
The probe script now pins `QT_WAYLAND_DECORATION=bradient` and REJECTS any
other value (the sampler's frame geometry is bradient-only; an adwaita
override reproduces the same false verdict), so the witness is
deterministic. Re-measured on the pinned default: system
bradient -> `NO SHADOW`; a second standalone bradient shadow implementation
(`ShadowsOnly` = 16 px on all sides, quadratic-falloff rounded-rect ring in
`QPalette::Shadow`, focused alpha 80 / unfocused 48, zero shadow when
maximized/fullscreen) -> `SHADOW PRESENT`, 52 pixels on all four sides,
first sample 182 -> 250 over ~14 px. Both this and the earlier cached-blur
prototype satisfy the probe flip; the upstream submission must carry ONE
implementation - reconcile before filing with qt/qtbase (tracked on #999).

## Verdict classification (#1009)

The verdict logic lives in `scripts/weston-shadow-verdict.py` (unit-tested by
`tests/weston-shadow-probe-test.py`) and classifies every outside-frame
sample relative to the backdrop **measured from the capture itself** — the
modal colour of the four far-field corner squares (issue #1056; the old
fixed `#FAFAFA` assumption rejected valid frames, because stock light
bradient ink `(250,249,248)` sits within two channels of it):

- `dark` — brightness at least 4 below the backdrop: the only shadow
  evidence. `SHADOW PRESENT` (exit 0) reports per-side counts, the strongest
  luminance drop and sample hex codes so the verdict carries its own values.
- `bright` — brightness at least 4 above the backdrop (caption bleed,
  decoration spill): never counted as shadow. When bright samples are the
  only anomaly the probe prints `INCONCLUSIVE` with the reason and exits 3;
  such a capture must not be accepted as shadow evidence.
- within tolerance (+/-4 brightness): ignored. The pre-#1009 verdict counted
  ANY non-backdrop sample as dark, which reproduced as a false
  `SHADOW PRESENT` from nine `#FFFFFF` + one `#FEFEFE` pixels above the frame
  (issue #1009, both reproduced at tag 0.57.0).

`PROBE FAILED` (exit 1) still covers an unanchored capture (no client rect or
no decoration band). The probe also rejects an unsupported
`QT_WAYLAND_DECORATION` override (anything but `bradient`) with exit 2 before
launching anything, because foreign decoration ink fakes a `SHADOW PRESENT`
verdict. Exit codes: 0 verdict, 1 probe failure, 2 unsupported decoration
override, 3 inconclusive.

## Reconciled upstream implementation (#999, 2026-12-10)

The two prototypes above are reconciled to ONE submission-ready implementation:
the quadratic-falloff rounded-rect ring (`ShadowsOnly` = 16 px on all sides,
suppressed for maximized/fullscreen, `QPalette::Shadow` alpha 80 focused /
48 unfocused). The cached-blur prototype is retired.

Fresh witness on the current harness and master tip: system bradient
`NO SHADOW`; patched plugin `SHADOW PRESENT`, 40 darkened pixels, symmetric
on all four sides (maxdrop 12, first sample `#475361`). The patch was
validated with `git am` onto a pristine `qt/qtbase` v6.10.2 tree
(`src/plugins/platforms/wayland/plugins/decorations/bradient/main.cpp`), reproducing
the tested file byte-identically. Full patch and evidence: #999.

The only remaining upstream step is human: Qt merges only from contributors
with a signed Qt Contribution Agreement via codereview.qt-project.org, so
signing the CA and filing the Gerrit change (plus a Qt bug for the missing
shadow) cannot be automated. No patched copy is bundled in the package
(design rule above).

Related: #720 (edge outline), #766 (platform decorations).
