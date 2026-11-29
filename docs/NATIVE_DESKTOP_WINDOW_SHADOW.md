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
  6.10 falls back to the client-side **Adwaita decoration plugin**
  (`wayland-decoration-client/libadwaita.so`), exactly what #856 observed on
  the packaged app. This is the only platform where a fix has an application
  surface to live on — see root cause.
- **Windows / macOS.** Native decorations own the shadow. To be checked on
  real hardware (subtask C); Electron relies on the same OS shadows there.

## Reproduction on this host (Qt 6.10.2, nested weston)

`scripts/weston-shadow-probe.sh` starts weston 14 (X11 backend) with a flat
`#FAFAFA` output background, runs a minimal decorated 600x400 Qt Quick
window, captures the weston output window, and samples pixels outside the
frame. Measured 2026-11-29 against Ubuntu's Qt 6.10.2:

| Sample, N px outside the frame | Backdrop | Native probe |
| --- | --- | --- |
| Left edge, 1..16 px | `#FAFAFA` | `#FAFAFA` (no falloff) |
| Bottom edge, 1..16 px | `#FAFAFA` | `#FAFAFA` (no falloff) |

The decoration that was painted is unmistakably the Qt Adwaita fallback: 40 px
dark titlebar (`#2E2E32`), centered title, three circular right-side buttons,
rounded top corners. The captured surface spans client + 1 px border only —
there is not even shadow padding around the frame. This reproduces #856 with
the same Qt series the Linux package ships.

## Root cause (Qt upstream)

`qt/qtwayland` `src/plugins/decorations/adwaita/` (dev branch, same code line
Ubuntu 6.10.2 builds):

- `qwaylandadwaitadecoration_p.h:56` — `// TODO: Implement shadows`.
- `qwaylandadwaitadecoration.cpp:47` — `constexpr int ceShadowsWidth = 10;`
  and a `Shadow` palette entry (`:416`) exist, so the scaffolding is present,
  but nothing ever paints a shadow, and the measured surface on this build
  does not even reserve the margin.

So the missing shadow is a Qt gap, not an application choice. There is no
application API to paint into the decoration margin of a decorated top-level.

## Decision

Rejected for the main window: switching to `Qt::FramelessWindowHint` with an
application-drawn shadow. It would drop the platform-standard decoration on
every platform (design rule: keep platform decorations; #720/#766 fixed the
opposite direction), resize/magnify/snap behaviour, and focus treatment, to
fix a cosmetic gap.

Accepted plan, split into subtasks:

1. **Subtask B (P2).** Implement the shadow in the Qt Wayland Adwaita
   decoration: port the shadow renderer that the proven QAdwaitaDecorations
   project uses (blurred rounded-rect, alpha-scaled `Shadow` colour, focus
   fade), verify with `scripts/weston-shadow-probe.sh` (falloff must appear
   outside the frame and follow focus), submit upstream to qt/qtwayland and
   track the distro package update. Until upstream lands, keep the fallback
   plugin as shipped by the distro — do not bundle a patched copy.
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

Related: #720 (edge outline), #766 (platform decorations).
