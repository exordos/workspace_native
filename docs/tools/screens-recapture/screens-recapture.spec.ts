/**
 * Full-frame reference scene re-capture for workspace_native docs/NATIVE_DESKTOP_SCREENS.md.
 * Untracked capture tool (issue #1543): renders the mocked messenger at 1440x900,
 * English, Blue Cold, light and dark, then writes PNGs + a geometry probe JSON.
 */
import { test, expect } from "@playwright/test";
import { WorkspaceApiMock } from "./helpers/workspace-api-mock";
import { seedAuthStorage } from "./helpers/seed-auth";
import { e2eOrgBasePath } from "./helpers/navigate-messenger";
import {
  E2E_ACCOUNT_ID,
  E2E_INSTANCE_ID,
  E2E_ORGANIZATION_ID,
  E2E_PROJECT_ID,
  E2E_USER_UUID,
  E2E_STREAM_UUID,
  E2E_TOPIC_UUID,
  usersSuccess,
} from "./mocks/workspace-default-responses";

const OWNER_KEY = [
  "account", E2E_ACCOUNT_ID,
  "instance", E2E_INSTANCE_ID,
  "organization", E2E_ORGANIZATION_ID,
  "project", E2E_PROJECT_ID,
  "user", E2E_USER_UUID,
].join(":");

const PEER_UUID = "66666666-6666-4666-8666-666666666666";
const DAY_A = "2026-07-15T09:30:00.000Z";
const DAY_B = "2026-07-16T10:00:00.000Z";

function message(uuid: string, author: string, content: string, createdAt: string) {
  return {
    uuid,
    project_id: E2E_PROJECT_ID,
    stream_uuid: E2E_STREAM_UUID,
    topic_uuid: E2E_TOPIC_UUID,
    author_uuid: author,
    payload: { kind: "markdown", content },
    user_uuid: author,
    read: true,
    pinned: false,
    starred: false,
    is_own: author === E2E_USER_UUID,
    reactions: {},
    reaction_users: {},
    created_at: createdAt,
    updated_at: createdAt,
  };
}

const SCENE_MESSAGES = [
  message("a1000000-0000-4000-8000-000000000001", PEER_UUID,
    "Good morning. Pushing the checklist from yesterday before standup.", DAY_A),
  message("a1000000-0000-4000-8000-000000000002", E2E_USER_UUID,
    "Thanks. I reviewed it overnight and left comments on the two open items.", DAY_B),
  message("a1000000-0000-4000-8000-000000000003", PEER_UUID,
    "Understood. The renderer fix lands today; the capture lane follows after it.", DAY_B),
  message("a1000000-0000-4000-8000-000000000004", E2E_USER_UUID,
    "Perfect timing - the reference scene is waiting on exactly that.", DAY_B),
];

function peerUsers() {
  return [
    ...usersSuccess(),
    {
      uuid: PEER_UUID,
      username: "peer-user",
      source: "iam",
      avatar: null,
      status: "active",
      status_emoji: null,
      status_text: null,
      first_name: "Robin",
      last_name: "Renderer",
      email: "peer@example.test",
      last_ping_at: DAY_B,
      created_at: DAY_A,
      updated_at: DAY_B,
    },
  ];
}

test.use({
  viewport: { width: 1440, height: 900 },
  deviceScaleFactor: 1,
  locale: "en-US",
  timezoneId: "UTC",
});

async function openScene(page: import("@playwright/test").Page) {
  const mock = new WorkspaceApiMock(page);
  await mock.install();
  // Routes registered after the mock install take precedence over it.
  await page.route(/\/messages\/?(?:\?.*)?$/, (route) => {
    if (route.request().method() !== "GET") return route.fallback();
    const url = new URL(route.request().url());
    if (url.searchParams.get("read") === "false") return route.fulfill({ json: [] });
    if (url.searchParams.get("uuid")) {
      return route.fulfill({ json: [SCENE_MESSAGES[SCENE_MESSAGES.length - 1]] });
    }
    if (url.searchParams.get("stream_uuid") === E2E_STREAM_UUID) {
      return route.fulfill({ json: SCENE_MESSAGES });
    }
    if (url.searchParams.get("topic_uuid") === E2E_TOPIC_UUID) {
      return route.fulfill({ json: SCENE_MESSAGES });
    }
    return route.fulfill({ json: [] });
  });
  await page.route(/\/users\/?(?:\?.*)?$/, (route) => {
    if (route.request().method() !== "GET") return route.fallback();
    return route.fulfill({ json: peerUsers() });
  });
  await seedAuthStorage(page);
}

async function setTheme(page: import("@playwright/test").Page, mode: string) {
  await page.evaluate(
    ({ ownerKey, mode }) => {
      localStorage.setItem(`workspace-palette:${ownerKey}`, "blue-cold");
      localStorage.setItem(`workspace-theme-mode:${ownerKey}`, mode);
    },
    { ownerKey: OWNER_KEY, mode },
  );
}

async function probe(page: import("@playwright/test").Page) {
  return page.evaluate(() => {
    const box = (el: Element | null) => {
      if (!el) return null;
      const r = (el as HTMLElement).getBoundingClientRect();
      return { x: r.x, y: r.y, width: r.width, height: r.height };
    };
    const byText = (re: RegExp, scope?: Element) =>
      Array.from((scope ?? document.body).querySelectorAll("div,span,p,h1,h2,h3,button")).reverse().find(
        (n) => re.test(n.textContent?.trim() ?? "") && n.getBoundingClientRect().height > 0,
      );
    const out: Record<string, unknown> = {};
    out.topbar = box(document.querySelector("[data-focus-zone='topbar']"));
    const find = document.querySelector("input");
    out.sidebarFirstInput = box(find);
    // The date pill is the <time data-day-divider> element itself (rounded-full
    // surface with px-3 py-1); text matching would select its enclosing
    // full-width sticky div instead, so select the pill directly and keep the
    // wrapper box as separate context.
    out.dateChipJuly15 = box(
      document.querySelector('time[data-day-divider="2026-07-15"]'),
    );
    const chip = document.querySelector('time[data-day-divider="2026-07-16"]');
    out.dateChipJuly16 = box(chip);
    const pill: Element | null = chip;
    out.dateChipPill = box(pill);
    out.dateChipStickyWrap = box(chip && chip.parentElement ? chip.parentElement : null);
    const main = document.querySelector("[data-focus-zone='main']") ?? document.querySelector("main");
    out.main = box(main);
    // Conversation header: the "N member" subtitle anchors the two-line strip.
    const sub = byText(/member.*online/i) ?? null;
    let header: Element | null = sub;
    while (header && header.getBoundingClientRect().height < 40) header = header.parentElement;
    out.conversationHeader = box(header);
    // Message list scroll container: nearest ancestor with vertical overflow.
    let scroller: Element | null = chip;
    while (scroller) {
      const oy = getComputedStyle(scroller).overflowY;
      if (oy === "auto" || oy === "scroll") break;
      scroller = scroller.parentElement;
    }
    if (scroller) {
      const cs = getComputedStyle(scroller);
      out.messageScroller = { paddingTop: cs.paddingTop, box: box(scroller) };
    }
    // Group gap: pill bottom edge to the top edge of the next message row.
    if (pill) {
      const pb = pill.getBoundingClientRect();
      const candidates = Array.from(document.querySelectorAll("div"))
        .map((n) => n.getBoundingClientRect())
        .filter((r) => r.y >= pb.bottom && r.y <= pb.bottom + 40 && r.height > 20 && r.width > 200)
        .sort((a, b) => a.y - b.y);
      out.gapPillToFirstRow = candidates.length ? candidates[0].y - pb.bottom : null;
    }
    // Sidebar rows: entries mentioning General in the left column.
    const generalRows = Array.from(document.querySelectorAll("div,span,p,button,a"))
      .filter((n) => (n.textContent ?? "").trim() === "General")
      .map((n) => {
        let el: Element | null = n;
        let hops = 0;
        let rowBox = box(el);
        while (el && hops < 6) {
          const r = el.getBoundingClientRect();
          if (r.height >= 40 && r.height <= 80) { rowBox = r; break; }
          el = el.parentElement;
          hops += 1;
        }
        return { x: rowBox?.x, y: rowBox?.y, height: rowBox?.height };
      });
    out.generalTextRows = generalRows;
    return out;
  });
}

test("full-frame reference scene re-capture (light + dark)", async ({ page }) => {
  await openScene(page);
  await setTheme(page, "light");
  await page.goto(`${e2eOrgBasePath()}/stream/${E2E_STREAM_UUID}/topic/${E2E_TOPIC_UUID}`);
  await page.getByPlaceholder(/message|сообщение/i).or(page.locator("textarea")).first()
    .waitFor({ state: "visible", timeout: 30_000 });
  await page.waitForTimeout(1500);
  await expect(page.getByText("Pushing the checklist", { exact: false })).toBeVisible({ timeout: 15_000 });
  await page.screenshot({ path: process.env.CAP_DIR + "/recapture-light.png", fullPage: false });
  const lightProbe = await probe(page);

  await setTheme(page, "dark");
  await page.reload();
  await page.getByPlaceholder(/message|сообщение/i).or(page.locator("textarea")).first()
    .waitFor({ state: "visible", timeout: 30_000 });
  await page.waitForTimeout(1500);
  await page.screenshot({ path: process.env.CAP_DIR + "/recapture-dark.png", fullPage: false });
  const darkProbe = await probe(page);

  const fs = await import("fs");
  fs.writeFileSync(
    process.env.CAP_DIR + "/geometry-probe.json",
    JSON.stringify({ capturedFrom: "workspace_ui fa6eb9f6", light: lightProbe, dark: darkProbe }, null, 2),
  );
});
