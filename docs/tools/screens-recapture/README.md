# Full-frame reference scene re-capture (issue #1543)

Re-renders the full-frame React reference scene behind
`docs/NATIVE_DESKTOP_SCREENS.md` ("Full-frame reference and next geometry
acceptance") at the pinned parity baseline `fa6eb9f6ca71cf667c0032d6a8197182401bfed5`
(workspace_ui app 0.11.1).

The capture uses the reference repository's own deterministic Playwright mock
harness (`e2e/helpers/workspace-api-mock.ts`, `e2e/helpers/seed-auth.ts`) so no
live service, credentials or production content are involved. The scene is
1440x900, scale 1, English, Blue Cold, light and dark, with a frozen two-day
synthetic conversation (`2026-07-15`/`2026-07-16`) inside the mocked `General`
stream topic.

## How to re-run

1. Checked out reference tree at the pinned baseline:

   ```sh
   git -C <workspace_ui> worktree add --detach <dir> fa6eb9f6ca71cf667c0032d6a8197182401bfed5
   ```

2. From that directory install dependencies (`npm ci`) and the Chromium headless
   shell (`npx playwright install chromium`), then copy the spec in from the
   workspace_native checkout that holds this README:

   ```sh
   cp <workspace_native>/docs/tools/screens-recapture/screens-recapture.spec.ts <dir>/e2e/
   ```

3. Confirm no other dev server listens on port 5173. The pinned Playwright
   configuration reuses an existing server while `CI` is unset, so a listener
   from another checkout would be captured and mislabelled with this pinned
   provenance. Stop any such server; this must print nothing:

   ```sh
   ss -ltn | grep ':5173' || true
   ```

4. Capture, from the pinned worktree directory `<dir>` created in step 1 (the
   spec and its mock helpers resolve from there):

   ```sh
   cd <dir>
   mkdir -p <out-dir>
   CAP_DIR=<out-dir> npx playwright test screens-recapture --project=chromium
   ```

   Artifacts: `recapture-light.png`, `recapture-dark.png` (viewport frame, no
   browser chrome) and `geometry-probe.json` (DOM measurements taken at capture
   time: topbar box, sidebar Find field, date-chip boxes and ancestor chain,
   sidebar row heights). The probe JSON records exactly which geometry claims
   the re-capture exercises; claims the mocked scene cannot exercise stay
   attributed to their previous provenance and are not restated.

## Provenance hash

The capture tree is pinned by the git tree object of `packages/web/src`:

```sh
git rev-parse fa6eb9f6ca71cf667c0032d6a8197182401bfed5:packages/web/src
# 65da08e0ab960eb7e92af1c1689fa835a0d5b071 (1,984 tracked files)
```

## Committed evidence

The capture run of 2026-12-12 (spec at `be0e78c5`, tree pinned by
`65da08e0ab960eb7e92af1c1689fa835a0d5b071` above) is retained under
`evidence/` so every re-proved claim in `docs/NATIVE_DESKTOP_SCREENS.md`
points at committed bytes:

| file | SHA-256 |
| --- | --- |
| `evidence/recapture-light.png` | `698db58873a48512f4d6654ffbacc844f40ff45a89f9b031db339d15a5fa90f4` |
| `evidence/recapture-dark.png` | `2828849b5a0c3127ec7d400645904124f32e0f40db6e94bc721f244ad4ae8ce2` |
| `evidence/geometry-probe.json` | `74dd6eebd4374c1702bf8cb285f36da66135909a22d69fefb1418d33b7bb74b6` |

The probe JSON records the pill box (`62.77x26`), its `34px` full-width
sticky wrapper box, the `12px` pill-to-first-row gap, the topbar and main
pane boxes, the sidebar Find field box and the sidebar row heights for both
themes; nothing else is re-proved by this run.

## Files

- `screens-recapture.spec.ts` - the capture spec (kept here because the
  reference repository is a read-only parity source for this project).
- `evidence/` - the retained light/dark frames and geometry probe of the
  capture run described above.
