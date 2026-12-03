# Native desktop development

The native preview lives in `packages/native`. It uses C++17, Qt 6.10 or later,
Qt Quick, and CMake 3.24 or later. It does not run the React application or load
Workspace in a WebView. The current scope and remaining acceptance work are in
[Native desktop parity](NATIVE_DESKTOP_PARITY.md).

## Versioning and releases

Use numeric `X.Y.Z` (`MAJOR.MINOR.PATCH`) versions and tags without a `v` prefix,
including while the application is a development preview:

- Increase X (MAJOR) for a change incompatible with the previous version or a
  major architectural rework; reset Y and Z to zero.
- Increase Y (MINOR) when a release adds new functionality while preserving
  compatibility; reset Z to zero.
- Increase Z (PATCH) for bug fixes and small corrections to existing functionality
  that preserve compatibility and do not add a new feature.
- Apply the highest applicable level once for the complete release: incompatible
  changes or a major architectural rework take precedence over new features;
  new features take precedence over fixes. Several compatible new features in
  one release require one MINOR increase, not one increase per feature. Internal
  refactoring alone does not require a MAJOR increase unless it is the substantial
  architectural rework described above.

### Selecting the next version

Start from the latest published release and classify the complete set of changes
that will actually ship since that release. Increase the applicable component by
one and reset the lower components as described above. For example, from `0.3.16`:

| Release scope | Next version |
| --- | --- |
| Bug fixes or small corrections to existing behavior | `0.3.17` |
| New compatible functionality, with or without fixes | `0.4.0` |
| Loss of compatibility or a major architectural rework | `1.0.0` |

Issue titles, milestones and the
[roadmap](CURRENT_DEVELOPMENT.md#next-ten-linux-releases) contain provisional
planning versions, not instructions to copy a number into CMake. Do not skip
MINOR versions merely to match one of those labels. If a feature planned as
`0.6.0` ships directly after `0.3.16`, its next compatible feature version is
`0.4.0`. Recalculate planning versions when delivery order or release scope
changes; a fix to an already shipped feature normally needs only a PATCH increase.

A PR that changes the product version must state its base release, the chosen
bump level and the change that justifies it. Recheck that choice if another
release is published before merging or tagging. Keep the CMake project version,
release tag, package version, release-note heading and comparison link consistent.
Published tags and immutable package contents keep their original versions.
A documentation-only change does not itself publish a product release.

The updater compares all three numeric components and selects the exact matching
archive name. Its transport tests cover patch, minor, two-digit and major
transitions with actual metadata and verified archive transfers. The existing
workflow and packaging version checks accept the same numeric format.

## Build and run

Install a matching Qt development kit for the target operating system, including
Core, Gui, Widgets, Network, Qml, Quick, QuickControls2, QuickDialogs2, Svg, WebSockets, Sql and
Test, plus the matching image-formats plugins (including WebP), Qt6Keychain, MD4C (including its HTML renderer), OpenSSL 3.2 or later
(Crypto and SSL), and Qt's `lrelease`
translation compiler. Test builds also use Qt's `lupdate` to check current public
source strings against the reviewed translation catalog. The runtime needs the QML modules used by Quick
Controls, Layouts, Dialogs, Effects, Shapes and the dialogs' folder-list model. Real remembered
sessions require a functioning operating-system secure credential service.

HEIC previews are mandatory on Linux (see `docs/NATIVE_DESKTOP_HEIC_PREVIEWS.md`), so the
configure step also requires the HEIC dependency set: `libheif-dev` provides the libheif
development files that CMake detects with pkg-config (and pulls in the `libheif1` runtime
library), `libheif-plugin-libde265` provides the `libheif-libde265.so` codec plugin that
HEVC-encoded HEIC files are decoded through, and `libde265-0` provides the runtime library
the plugin loads from next to it. A missing one of these fails CMake configure on Linux.

On a Debian/Ubuntu development machine:

```sh
sudo apt-get install --no-install-recommends cmake ninja-build patchelf qt6-base-dev qt6-image-formats-plugins \
  qt6-declarative-dev qt6-svg-dev qt6-svg-plugins qt6-websockets-dev qt6-l10n-tools qt6-translations-l10n qt6-wayland qtkeychain-qt6-dev libqt6sql6-sqlite libmd4c-dev libssl-dev \
  libheif-dev libheif1 libheif-plugin-libde265 libde265-0 \
  qml6-module-qtquick qml6-module-qtquick-dialogs \
  qml6-module-qt-labs-folderlistmodel \
  qml6-module-qtquick-controls qml6-module-qtquick-layouts qml6-module-qtquick-effects qml6-module-qtquick-shapes \
  qml6-module-qtquick-window qml6-module-qtquick-templates \
  qml6-module-qtqml-workerscript
```

Use a distribution or Qt kit that supplies Qt 6.10 or later; installing older
distribution packages does not meet the CMake version requirement.

Root-level logs, `err.txt`, and CTest's `Testing/` directory are local build
artifacts. Run `sh packages/native/tests/repository-artifacts-test.sh` from a
Git checkout to verify that they stay out of the index.

From the repository root:

```sh
cmake -S packages/native -B packages/native/build -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build packages/native/build --parallel 4
packages/native/build/workspace-native
```

On Windows or macOS, select the installed Qt kit with `CMAKE_PREFIX_PATH` when
CMake cannot locate it. Use a compiler matching that kit. The repository
packages native x64 and arm64 previews for both Windows and macOS and launches
the relocated archives on fresh runners of each architecture. Both Windows jobs
also install, launch and remove the per-user MSI. On Windows ARM64 the ARM-native
ZIP and installed executable each showed a window, restored it on a second
launch, and exposed the Server address field to UI Automation. [Windows ARM64 acceptance](https://github.com/exordos/workspace_native/actions/runs/44839010293/job/136650913949)

Windows x64 and macOS verified plain-text clipboard input, signed in to a
loopback fixture, restored the rotated account after process restart, and removed
it from the OS credential store on sign-out.
The Windows x64 and macOS arm64 previews also uploaded a file selected in the
native file chooser. On Apple Silicon, Launch Services opened the requested
message in both a running application and a new process.
The Intel macOS package also launched on a clean Intel runner after
verification of its Mach-O architecture and ad hoc signature. [Windows and macOS packaging](NATIVE_DESKTOP_PLATFORM_PACKAGING.md)

The [platform matrix](NATIVE_DESKTOP_PARITY.md#acceptance-plan) records the
desktop, installation and live-service checks separately.

## Stage and inspect the runtime

The application embeds its QML as an executable module. Qt's
[QML deployment command](https://doc.qt.io/qt-6.10/qt-generate-deploy-qml-app-script.html)
scans the actual imports and installs their runtime plugins. Linux installation
uses `patchelf` for copied plugins and
[the copied Qt/keychain/image-codec libraries](../packages/native/cmake/FinalizeLinuxRuntime.cmake.in).
Some distribution Qt builds remove library RPATHs; executable RUNPATH alone does
not resolve their transitive dependencies inside the package.

Always install into a disposable staging directory rather than the system:

```sh
cmake --install packages/native/build --prefix /absolute/path/native-stage
python3 packages/native/tests/verify-installed-runtime.py /absolute/path/native-stage
# With BUILD_TESTING enabled, also exercise the packaged TLS/crypto providers:
python3 packages/native/tests/verify-installed-runtime.py /absolute/path/native-stage \
  --probe packages/native/build/native-runtime-probe
```

The [installed-runtime check](../packages/native/tests/verify-installed-runtime.py)
verifies required QML modules, actual plugin files, platform and SQLite driver
plugins, `qt.conf`, and the bundled Markdown parser and license. On Linux both
`libmd4c` and `libmd4c-html` must resolve inside the staging directory, including
the HTML renderer's transitive dependency on the parser.
The matching OpenSSL Crypto/SSL libraries and license are copied from the selected
SDK. The executable directly initializes SSL so the loader resolves that private
pair before a host dependency can bring in a system SSL library. The runtime
check guards this direct dependency. Its optional noninstalled probe exercises
message/grant encryption, PNG/JPEG/GIF/WebP and SVG decoding and the Qt TLS backend, checks their actual mapped
library paths, and removes its temporary staged executable afterward. It uses
synthetic values and performs no account or network requests.
Linux deployment explicitly includes the Wayland platform, XDG shell and client
graphics/decoration plugins in addition to XCB. Plugin selection uses Qt 6.10's
deployment interface. A successful developer-window test does not prove those
dynamically loaded plugins are present in the package.
On Linux, launch the staged executable visibly and pass its PID with `--pid PID`
to check that loaded Qt/keychain/QML/plugin/Markdown libraries come from that staging
directory. Give the launch separate `XDG_CONFIG_HOME`, `XDG_DATA_HOME` and
`XDG_CACHE_HOME` directories so acceptance cannot consume or modify a real saved
session. Close that process and remove temporary settings when finished.

Staging checks reproduced missing QML imports, SQLite/Markdown dependencies and
transitive Qt libraries loading from the host. A later actual Wayland launch also
failed because Qt's default deployment had copied only XCB. These cases are now
covered by the installed-runtime check and explicit deployment selection.

The frozen V13 Linux stage with the tray passed the nine-module/plugin check and
showed its anonymous sign-in window on the current Wayland desktop. All 42
observed Qt/keychain/QML/plugin/Markdown libraries mapped inside that stage.
Alt+F4 hid it while its process stayed alive. A second launch exited with code 0
and restored the same primary process; Ctrl+Q then ended that process with code 0.
Its isolated settings/cache/data directories were removed. Earlier, a
temporary staged cache probe also completed a SQLite write/read with its
Core/Sql/SQLite driver inside the package, followed by helper/database cleanup.

These checks establish startup and this anonymous-window lifecycle on this host.
They do not establish full functional behavior, a clean-machine installation,
relocation across machines or distributable installer/signing/update acceptance.
The unregistered staging app still reports a host-portal app-ID warning; actual
portal dialogs and an installed desktop registration remain unaccepted.

The later V14b integrated run passed all 19 CTest groups, including 218 controller
cases and 74 window cases. Its stage passed the ten-module runtime check, the
synthetic message/grant and TLS probe, and an actual anonymous Wayland launch.
All 46 observed Qt/keychain/QML/plugin/Markdown/Crypto/SSL mappings came from the
stage. Close/hide, same-process second-launch restoration and Ctrl+Q exit passed
again; the process and isolated settings were removed. The probe regression first
reproduced a host `libldap` dependency loading system SSL while Crypto came from
the stage, and passed after the executable retained its direct SSL dependency.
This remains a check on the current Linux host, not installer or full-account
acceptance.

The V15 integration adds the ordinary stream aggregate and initial encrypted
key-vault foundation. All 20 regular CTest groups passed in 272.21 seconds, with
675 cases including suite initialization/cleanup: 252 controller, 84 visible
window and 21 key-vault cases among them. The ten-module staged check, synthetic
message/grant/TLS probe and anonymous Wayland lifecycle also passed; all 46
observed runtime mappings resolved inside the stage. Closing hid the window,
a second launch restored the same process, and Ctrl+Q exited with code 0.
The process and isolated settings were removed. The separate opt-in key-vault
test passed with a real, private GNOME Keyring provider as described in
[Native cryptography](NATIVE_DESKTOP_CRYPTO.md#initial-durable-key-vault).
This does not connect the vault to encrypted-chat presentation or establish
live-server, full feature/pixel or installer acceptance.

The later frozen V16b integration passed all 20 groups in 448.37 seconds,
with 945 Qt cases including initialization/cleanup. It included ordinary channel
creation, the 48-case key vault and the then-current 54-case response cache.
The staged runtime and anonymous Wayland close/restore/quit checks passed.

The frozen V17 direct-chat/cache integration is **not accepted**. Its 20-group
run completed in 554.22 seconds: 19 groups passed, including all 591 controller
cases, but the window group reported 135 passes and one failed case. The
unselected-channel sidebar topic form did not become visible after its context
menu action. An instrumented isolated check and a later complete 136-case window
run passed, without reproducing the cause; neither run resolves this failure.
The exact frozen
source and failed logs are retained. Separately, the same core passed 705 cases
both regularly and with ASan/UBSan/LSan, without skips or diagnostics. That count
covers Controller, Domain, Cache57 and Cache Service44, not the QML window suite.

The subsequent topic-publication change passed all 612 controller cases both
regularly (379.976 seconds) and with ASan/UBSan/LSan (434.351 seconds), without
skips or diagnostics. Its focused 72-case run covers publication after navigation,
token/ACL/cache replacement, exact attempt identity, subscriber destruction and
GET-only recovery. A topic form can bind the admitted UUID through
`topicCreationAttemptId` and independently track the current owner/runtime through
`topicCreationContextKey`; the existing stream context key remains the target ACL
witness. These checks cover the controller and local HTTP/WebSocket fixtures.
The global topic form now uses that flow. Matched English/Russian light/dark
component captures preserve the reference's dialog, selector, input and dropdown
rectangles; font/shadow and full-shell differences remain. The later frozen V18
window run is **not accepted**: 167 cases passed and one failed in 190.851 seconds.
The sidebar form again did not open, this time in the 128-codepoint name case;
all five menu input/action signal counts were zero. The two earlier tab/layout test errors were
corrected separately, with a controlled rendered-frame proof for layout readiness.
Their correction does not explain the menu failure or establish a product fix.

A later low-overhead input trace reproduced the V18 failure: the actual press was
at y=226 while the popup occupied y=203..213. Its row was already 36px high, but
the popup still had only its 10px padding because ListView content height was
zero. The menu closed before later route invalidation; no action signal fired.
A controlled rendering probe observed the complete 46px popup before the first
render, so it did not prove that a 10px frame was displayed. The correction is
test readiness: wait for the real source row's full layout and containment before
the existing real mouse click. The deterministic helper regression first failed
at 10px, then passed at 46px. One original-order 23-function prefix passed all
98 cases in 109.485 seconds. Product QML and its menu height remain unchanged.
The original V17 failure lacks this immediate input trace and is retained.

Two separate visible regressions reproduced direct-chat captions retaining UUID
fallbacks after the user directory arrived and after a peer rename. The controller
now notifies the stream model when a displayed peer name changes. Both scenarios
and all 612 controller cases passed; eight real OpenGL component captures retained
the existing form geometry in both locales and themes. These reviewed changes
and the menu test correction are combined in frozen V18c. Its complete 20-group
regular run passed in 586.986 seconds, with 1155 Qt cases including suite
initialization/cleanup, 612 controller cases and 171 window cases. The release
stage passed the ten-module dependency check and synthetic TLS/message/grant
probe. Its actual anonymous Wayland launch mapped all 46 observed runtime
libraries inside that package. Close/hide, same-process second-launch restoration
and Ctrl+Q exit passed; the process and private settings were removed. This
accepts the coherent local component run and this anonymous lifecycle on the
current host. Archive, encrypted content, complete pixel/feature parity,
live-account acceptance and distribution/installer acceptance remain open.

A separate frozen Archive core candidate passed four complete groups in both
regular and ASan/UBSan/LSan builds: Controller 667, Cache 58, CacheService 47 and
Domain 13 cases, including suite initialization/cleanup. All 785 cases passed
in each mode without skips or sanitizer diagnostics. The frozen 237-file input
remained unchanged, and its test processes and temporary runtime directories
were removed. Its retained-catalog correction uses one existing worker put to
save a local projection and revoke freshness, including a real 64-control queue
pressure regression. The earlier four-failure run and subsequent pressure failure
remain preserved. This is private core acceptance only: the shared V18c source
and its 20-group result above do not yet include Archive. Separate UI and
message-placement integration gates remain in progress.

The coherent V18b source includes those test-only corrections and the same product
QML. Its release build, installation, ten-module dependency check and synthetic
TLS/message/grant probe passed. An actual anonymous Wayland launch mapped all
46 observed runtime libraries inside the stage. Close/hide, second-launch
restoration of the same process and Ctrl+Q exit passed; the process and isolated
settings were removed. A five-second idle sample recorded no CPU ticks and no
physical read/write-byte increments; RSS was approximately 224 MiB. This sample
does not establish a memory peak, network/API traffic or authenticated workload
performance. The subsequent 19-group component run passed in 415.696 seconds,
including all 612 controller cases. It explicitly excluded the known failing
window group; no combined 20-group or full-application acceptance is claimed from
it.

The V17 stage passed the bundled TLS/HPKE probe and all 46 observed runtime
library mappings resolved inside the package. Anonymous Wayland close/hide,
same-process second-launch restoration and Ctrl+Q exit passed; its process and
private settings were removed. A process-scoped accessibility probe exposed
52 nodes through AT-SPI. A separate anonymous probe verified the password's
numeric protected-text role and `Password` description; its accessible name was
empty. Reader announcements and complete screen-reader acceptance remain
unverified. These checks do not
accept live-account creation, desktop registration, an installer or full parity.

The packaged Qt translation regression separately reproduced English `Cancel`
under the Russian locale: deployment merges Qt catalogs into `qt_ru.qm`, while
the earlier binding requested only `qtbase_ru.qm`; the generated Linux `qt.conf`
also omitted the actual `share/qt6/translations` path. The locale binding now tries
the merged catalog first, retaining the separate SDK catalog as a fallback, and
Linux finalization records the deployed path. The installed-runtime checker guards
that file and path. A probe using the actual staged runtime now returns Russian
Qt and application labels; it does not establish translated host-portal dialogs.

## Session and preferences

Enter an HTTPS server origin, sign in with username/password and an optional OTP,
then choose an accessible project. The client verifies the issued project/user
through IAM introspection before showing messenger data. Access credentials remain
in the C++ transport/session layer. After verified user/project introspection,
[Session](../packages/native/src/session.cpp) remembers the refresh credential in
[QtKeychain](../packages/native/src/session-vault.cpp), with plaintext fallback
disabled for reads, writes and deletes. A private settings file contains only safe
saved-account metadata; its identity key binds canonical HTTPS origin, project and
user. Passwords and one-time codes are not saved and are cleared from the form.

The sign-in screen lists real saved project/login/server metadata. Continue reads
the secure store, refreshes and verifies the expected identity before entering the
shell. Remove and explicit sign-out forget the selected saved identity. Offline
restoration and internal sign-in resets preserve saved accounts; terminal rejected
credentials invalidate their own saved entry. A secure-store warning is visible
without cancelling a verified session or its realtime snapshot. Actual OS keychain
permission/lock/restart behavior and live restoration still need acceptance.

The profile trigger prefers the current viewer's verified project-directory
first/last name or username, with verified IAM display name/username/email as a
fallback. The email and identity remain the verified IAM whitelist; the directory
name does not change the account UUID or credential identity. New sign-ins and
sign-out clear the previous profile; identity mismatches never publish the
rejected metadata. The source-sized 36px avatar retains its initial fallback;
name/email labels use plain text and elision. Uploaded profile images are rendered
through the bounded avatar service below. Static normalized presence and own status
labels now appear; manual status editing/reporting, profile navigation and editing
remain open.

[NativePreferences](../packages/native/src/native-preferences.cpp) stores the four
palettes, light/dark/system mode and English/Russian language per opaque owner hash,
separately from anonymous preferences. The language initially follows the system's
Russian/English language, with English fallback. The embedded reviewed Qt catalog
updates existing QML bindings without restarting and translates public C++ errors;
Qt's built-in translations load when present. The locale suite checks live
switching, scoped restoration, catalog completeness and argument preservation.
Picker-package labels deliberately remain English, matching the source web app's
unmodified emoji-picker-react configuration even when its app language is Russian.

Sidebar preferred width is global, defaults to 299 and validates
against 240–720 before viewport clamping. System mode follows Qt style hints.
Unknown stored values and invalid owner keys fall back safely. This settings file
has no credentials, server addresses, logins or user/project UUID fields. Electron
local-storage migration and the remaining settings are still open.

The global disk-cache setting defaults to **10 GB = 10,000,000,000 bytes** and accepts
whole values from 1 to 1000 GB. The production
[cache/preferences binding](../packages/native/src/native-app.cpp) applies it before
opening the cache and on committed setting changes; cache failures are visible in
settings. A setting value is distinct from proof that a large existing cache has
finished shrinking; see the response-cache constraints below.

Emoji suggestion history is scoped to the same opaque owner. It retains at most
14 MRU entries and presents them by frequency, with MRU ties, as in the pinned
picker. Separate daily counters cover exactly the current and previous six UTC
dates. Only an exact current owner and known canonical catalog identity can update
these bounded counters. Picker clicks update suggestions immediately; quick-use
counts update only after the controller confirms a new local addition, not after
removal, rejection, uncertain replay or a previous owner's result. Owner changes
replace history before emitting appearance/language notifications, so synchronous
observers cannot read the previous owner's history during a theme change.

The same preference store can attach to the production `QWindow` to retain its
normal geometry and maximized state globally. Move/resize persistence is batched
for 350 ms and flushed on application exit. Minimized/maximized dimensions do not
overwrite normal bounds; removed monitors and malformed positions restore onto
an available screen. An actual staged Linux launch reproduced maximized-window
normalization after a second launch, then passed after explicit state restoration:
the same process/window returned maximized and retained its 1100×720 normal size.
Visible minimized/hidden regressions cover this case. Electron state migration,
Wayland and other window-manager/display-scaling combinations remain open.

Do not put credentials in command arguments, fixtures, source files or logs.

## Desktop integration

The Quick main window now runs under `QApplication` so the separate
[desktop adapter](../packages/native/src/native-desktop.cpp) can use Qt Widgets
for the operating-system tray menu. Messenger presentation remains Qt Quick.
The tray reuses the source normal/unread PNG assets. Its Messenger entry and
primary activation restore the existing window through the same preference-aware
activation path as a second launch. A close request hides the window only while
the OS reports an available tray and the icon is visible. Without that recovery
path, closing exits normally.

Tray Quit and the conventional desktop quit key request the same asynchronous
cache shutdown as normal closing. The main loop exits after the cache worker
finishes; a hidden window does not prevent an explicit quit. The shortcut also
retains Qt's platform-provided Quit bindings. The menu uses the application
locale and the current verified account's aggregate channel unread count.
On Linux, the same count drives the dock badge through the LauncherEntry
protocol used for updater progress. The dock shows `1` when unread is present
and hides the badge at zero, matching the Electron desktop behavior. The
adapter republishes the active badge every two seconds for late subscribers.
Mail and Calendar entries remain explicitly unavailable until those sections
have their native implementation.

The [desktop component tests](../packages/native/tests/native-desktop-test.cpp)
cover close/restore, unavailable or disappearing tray, hidden-window quit,
normal/unread icons, unsupported entries and real key-event dispatch. They
simulate tray availability and do not establish real desktop-host registration,
tray activation, Linux distribution coverage or Windows/macOS acceptance.
The frozen V13 stage passed actual available-tray close/hide, second-launch
restoration and keyboard quit on the current Wayland host. Actual tray-icon click,
native menu activation and the unavailable-tray fallback on a real desktop remain
unaccepted; the component tests cover their application-side behavior.

For measured disk-cache costs and the remaining large-shrink performance gap,
see [cache benchmarks](NATIVE_DESKTOP_CACHE_BENCHMARK.md).

## Messaging, realtime and files

The [startup directory regression](NATIVE_DESKTOP_STARTUP.md) covers hidden user
pickers during cold and warm-cache bootstrap, with visible interaction checks and
repeatable publication/liveness measurements. Full startup acceptance remains open.

### Response cache

[NativeCache](../packages/native/src/native-cache.h) is a bounded SQLite response
cache, separate from authentication, credentials and mutation confirmation. It
accepts an owner only after verified session introspection; the partition hash
binds the canonical server origin, project and user. Async callers retain a lease
whose generation also changes across cache-service replacements. Explicit removal
of a verified saved account can erase its partition without exposing its rows or
switching the active owner.

The private `messenger-v1` cache directory uses mode 0700 on Linux and database,
WAL and shared-memory files use 0600. Symlinks, unrelated/future schemas and failed
SQLite operations fail closed to network behavior. Typed DTO whitelists exclude
IAM credentials and arbitrary nested fields; encoded encrypted/control payloads
remain encoded. The default global disk budget is **10 GB (10,000,000,000
bytes)**. Settings expose integer 1–1000 GB; the storage API accepts 1 MiB–1 TB.
The budget includes the database, WAL and shared-memory file, with global LRU
eviction across owners. There is no default page-count ceiling or 32/64 MiB
ceiling. Explicit small test policies can still limit payload bytes/entry count.
The 8 MiB response-entry ceiling remains; tiny physical budgets lower the accepted
entry size to leave journal space. Larger entries are skipped rather than truncated.
SQLite grows on demand and does not preallocate the configured capacity.

The SQLite page cache stays at 2 MiB and in-process fresh-page bookkeeping is
limited to 4096 keys without deleting the other disk pages. Schema v2 adds a
message-to-page index; v1 migration preserves saved rows and rebuilds this index.
Confirmed-read patches and canonical message projections visit only matching pages
in indexed batches of at most 128 keys. They retain raw encoded payloads, page
cursors and ages, and never stamp patched pages fresh. Cache totals
are derived from actual blob lengths once on open or an external data-version
change; indexed per-row deltas and LRU batches avoid whole-cache scans on ordinary
reads/writes/stats. A damaged `size` column cannot bypass either the payload or
physical limit. An external writer also clears warm trust. Storage failures are
optional and report safe text through `errorChanged`.

[NativeCacheService](../packages/native/src/native-cache-service.cpp) runs the
synchronous storage API on one serial worker. The GUI keeps only status snapshots
and owner/lease guards. Optional writes have an eight-job, 32 MiB compact-JSON
queue bound; superseded same-page writes coalesce. Canonical message projections
share this bound and coalesce only for the same owner, route, UUID and field mask.
Independent payload, star and reaction updates preserve their FIFO order. A hard
route invalidation drops matching queued snapshots/projections before its durable
erasure, while unrelated routes keep their admitted work. Required erasures have reserved
admission separate from the bounded ordinary control queue, so a full read-patch
queue cannot silently discard an accepted account cleanup. Closing, changing owner
or superseding maintenance cancels storage work between bounded SQL/row/vacuum
steps. Shutdown stops admission, finishes accepted bounded writes and required
erasures, then closes the worker's SQL connection. The application keeps its event
loop alive until `shutdownFinished`; worker threads are never detached.

An explicit saved-account removal waits for successful exact-owner disk cleanup
before removing its credential/card. A failed, destroyed or replaced service keeps
the saved account and clears the pending UI state. Sign-out revokes authentication
immediately and queues required cleanup before clearing the identity; a later
cleanup failure is reported separately. Acceptance of that queued operation is not
proof of completed disk erasure. Erasing an inactive account through an already
open store preserves the active owner's warm trust.

Setting a limit accepts a request; it does not claim the physical change has
finished. Requested and applied values, availability, usage and maintenance state
are separate. A live reduction or cold open with a lower limit must finish LRU
deletion, checkpoint and any remaining physical reclamation before publishing
that applied limit.
Reads bypass unavailable maintenance instead of waiting behind it. Controller
navigation starts authoritative HTTP immediately during cold open or resize. If
messenger HTTP fails before disk open finishes, one pending hydration per visible
collection can still show saved rows when the worker becomes ready, without a
second automatic HTTP attempt. Late disk replies cannot replace newer REST or
realtime results, another route, account, owner lease or replacement service. A
cache-only revision change during a still-current warm lookup falls back to HTTP
rather than leaving that collection empty. Ordinary usage notifications do not
restart hydration or create request loops.

If a user opens a cached topic before its channel catalog finishes loading, the
topic selection shares the channel’s original request. When a request has
already failed, navigating among cached topics does not retry it. The saved-data
banner clears after the
current catalog, users and message history have been confirmed.

Controller and real-window regressions exercise warm navigation, delayed opening,
failed messenger revalidation, worker replacement and two-process restoration.
Standalone worker and production preferences-binding checks cover their separate
contracts; these local fixtures do not establish production or packaged offline
acceptance.
During reduction the old allocation and a bounded transaction journal coexist
until vacuum completes; the new final bound is not an assertion of zero temporary
peak. `sampledPeakDiskBytes` records post-commit samples before explicit
checkpointing and does not observe every internal SQLite write. The 1 MiB
regression samples database+WAL+SHM, including repeated LRU updates from cache hits.

During reduction, a store with a small existing freelist temporarily enables FULL
auto-vacuum before LRU eviction and restores INCREMENTAL afterwards. Each bounded
DELETE therefore reclaims its free pages before they accumulate into a large
freelist. The initial free allocation must fit within `entryLimitBytes()` (at most
8 MiB, smaller for tiny budgets), avoiding a large opaque automatic compaction.
Cancellation after an actual deletion, restart, newest-page preservation and
restored normal mode have regression coverage. The resource regression measured
9,240,576 accumulated free bytes in the predecessor and zero with this path; it
does not assert a wall-clock speed threshold. Normal reads/writes keep the
existing 4 KiB file layout and 2 MiB SQLite page cache.

Already large freelists retain the cancellation-aware fallback. It uses at most
256 explicit single-page vacuum steps per
transaction, also scaled down for small budgets, with cancellation checks between
steps. QSQLITE treats SQLite's zero-column vacuum rows as a non-select result, so
`incremental_vacuum(256)` followed by `QSqlQuery::next()` reclaimed only one page
in the measured driver. Checkpointing that one-page operation caused excessive
I/O. The predecessor resize regression recorded 2488 successful checkpoints before
that fix and 22 with bounded transactions, while preserving the newest page and final
physical limit. A separate cancellation regression reopens the interrupted
database and finishes its reduction without losing that page.

Rows written in the current verified session have a 120-second freshness window.
Reopening or disconnecting clears that in-memory freshness, so cached rows can
hydrate immediately but require server revalidation. Route invalidation removes
all pagination variants of a removed conversation/message. Confirmed local and
realtime read flags retain stale saved pages. Verified edit, star and reaction
GET responses now project only their owned fields into saved raw history; a
verified send can insert into an existing head page, capped at 50 rows. It never
manufactures a missing page or replaces an existing row from an older send
confirmation. These writes add no HTTP requests. Raw ciphertext and control
payloads remain intact, including during independent star/read/reaction changes.
Normal message events project their validated DTOs; ordinary channel/topic catalog
updates retain stale snapshots. Deletion, archive and changed channel access or
encryption still erase the affected cached data.

The controller fences canonical callbacks by API generation, cache service/lease,
route and monotonic revisions for each changed message field. Revisions are kept
only for the loaded window and active mutation intents, so A→B→A events reject a
delayed B confirmation without retaining an unbounded event UUID registry. A known
deletion keeps a tombstone through active confirmations; deletion also removes
queued matching cache refills/projections. A response cache remains separate from
the realtime cursor: cursors stay in memory, and every mutation still requires
authoritative confirmation. Retained pages display as stale and cannot grant
permission to send, react, upload or paginate while revalidation is incomplete.
The controller reuses verified warm pages and stales affected routes after normal
mutations. Four visible topic selections across two conversations
make two history GETs; two stream selections make one topic-list GET in the
synthetic window regression after read-marker traffic has settled. These counts
cover navigation GETs, not authentication, realtime polling or read-marker requests.
They do not establish live-service performance acceptance.

Saved rows display under the existing chat-loading pattern: a small top-left
status chip while updating, then the compact error/retry flow on failure. Reads,
uploads and server mutations remain unavailable until catalog, topic, history and
realtime trust checks pass. Draft composition stays local. An open message editor
retains its text during revalidation and disables Save; owner or route changes
close it. This stricter mutation boundary avoids trusting stale encryption/ACL
metadata.

A real two-process window regression writes history through HTTP in the first
process, then hydrates the persisted rows before delayed history GETs in the
second. It covers failed revalidation/retry, updated/deleted rows, existing-row
reaction readiness notifications and identity replacement. Both processes use
verified synthetic IAM responses; fully offline authentication, production
cross-client reconnect and packaged offline restoration remain separate acceptance.

Run the focused storage regressions with `ctest --test-dir packages/native/build
-R '^native-native-cache$' --output-on-failure`. They also report read/write times
for a synthetic 50-message page. A 4352-page case verifies zero whole-cache scans
after opening, the 4096-key freshness bound and a real queued Qt event-loop
put/get; it reports median/p95 write and event-loop times. Scaled regressions
retain more than 512 pages and 64 MiB, reduce/reopen physical limits, test actual
WAL growth from hits and preserve explicit tiny-policy checks. These measurements
deliberately have no flaky wall-clock pass threshold. Actual default-capacity
fill/RSS/shrink acceptance is reported separately from these scaled fixtures.
The `native-native-cache-service` and `native-native-cache-preferences` targets
cover worker responsiveness with a real SQLite lock, cancellation, bounded queue
admission, privacy erasures, callback lifetime/thread ownership, coherent snapshots
and the production requested/applied settings binding. Observer-deletion cases
cover every public status signal and queued completion with ASan/UBSan/LSan;
controller cleanup tests also verify that a destroyed service cannot leave a
saved-account card permanently busy or claim unconfirmed removal.

### Current messaging coverage

The preview reads channel/topic history and supports basic plain Markdown message
input, send verification, copying, quoting and editing/deleting own messages.
Starred metadata and its tested core method do not add an extra context-menu
affordance absent from the pinned source. The [native renderer](../packages/native/src/native-markdown.cpp)
uses MD4C's escaped GFM HTML with raw HTML disabled, then applies the existing
restricted Qt rich-text conversion. This keeps soft and hard line breaks inside
one paragraph; true paragraph boundaries retain their 4px gap. Fixed generated
task-list and strike tags are adapted for Qt, without enabling input HTML.
Raw message HTML does not execute, unsafe links lose their targets, and rendering
cannot fetch resources. Resource denial is installed before HTML import.
Secret-fragment labels/envelopes stay masked in visual and accessible message
text. Typed Workspace references preserve identity; file/image/video references
enter the save flow, while other navigation and media previews remain incomplete.
Encrypted message text is not exposed and plaintext sends to encrypted channels
are blocked. Full Markdown/URN/encryption interoperability remains unaccepted.

Bubble widths are measured from the sanitized rich fragment rather than plain
Markdown text. Eligible trailing root paragraphs reserve the 12px timestamp and
8px metadata gap inline; block tails and messages with reactions retain a footer.
Clock text is escaped before adding a controlled transparent reserve. Accessible
message names continue to use the renderer's masked plain output. Rich text and
Column layout are resolved for instantiated rows before restoring the viewport;
offscreen rows remain virtual. Source-component comparisons are synthetic scene
checks, not complete visual or live-service acceptance. Inline code styling,
shadows and the remaining content components still require matched checks.

[Realtime](../packages/native/src/realtime-client.cpp) establishes an epoch,
waits for the controller snapshot, catches up through paginated REST events and
uses WebSocket wakeups. Acknowledged cursors remain in memory and are scoped to
server/project/user. Generation changes, cursor expiry and reconnect have explicit
recovery paths. Selected message/topic/stream/read/user reducers exist; complete
event coverage, background accounts, durable cache/outbox and live cross-client
delivery remain open.

Read boundaries use the bottommost loaded bubble intersecting the actual message
viewport after a 250 ms batch. The scene requires an active, visible, nonminimized
window, a selected ready conversation and no blocking menu, dialog or picker. It
recomputes geometry at dispatch; cached offscreen delegates and the last model ID
are not substitutes for a visible anchor. The controller confirms the exact
server marker before updating loaded read flags. If the POST returns
`X-Workspace-Mutation-Id`, its message snapshot can already say `read: true`
while earlier messages are still unread. The controller checks that operation's
owner-scoped receipt with bounded retries and updates the loaded flags after
`applied`. Realtime `topic.updated` and `stream.updated` supply the counters
as their separate projections settle, including for servers without the
journal header. Those servers keep the exact-message confirmation path. The
controller fetches counters directly after confirmation if it has no realtime
client. Initial unread positioning, durable reading positions and the remaining
read/notification workflows are still incomplete.

The scene reconciles verified message rows by UUID and preserves the first visible
bubble and its offset when incoming messages arrive while reading history or an
older page is prepended. Incoming messages follow the tail only when the view was
already within the source's 80px bottom threshold. A verified local send pins the
newly inserted row through the controller's exact completion signal; an own
message arriving from another client does not imply that local send intent.
Virtualized variable-height rows are laid out before read markers are considered.

Reaction chips use confirmed ownership metadata, native Unicode glyphs and the
source's spacing, corners and accent states. The 320×360
[picker](../packages/native/qml/NativeReactionPicker.qml) virtualizes the pinned
source categories and 1,895 eligible neutral bases, with search, skin selection,
500ms variations and a fourteen-entry suggested history. The core retains all
3,979 wire identities. Package labels deliberately remain English as in the source.
The bounded [quick capsule](../packages/native/qml/NativeQuickReactions.qml) shows
six base choices plus up to five popular identities from seven UTC days; only a
verified new local addition records quick usage. Suggestions record picker clicks.
Both histories use the existing opaque-owner preference scope.

The visible quick capsule raises its owning list delegate above adjacent bubbles.
Its full frame owns wheel input: each angle notch moves one 36px reaction row,
while pixel deltas and fractional angle steps retain their precision. Both ends,
the frame border and lists that already fit consume the event. The conversation's
wheel observer sits below message delegates in the scrolling content item, so
ordinary conversation scrolling keeps its existing notch mapping.
`quickReactionsPaintAndReceiveClicksAboveAdjacentMessages` checks actual rendered
overlap and the target of a real click for own/peer messages, including scrolling,
variable row heights and delayed image dimensions.
`quickReactionWheelStaysInsideCapsule` delivers real wheel events and checks both
scroll offsets, precise gesture phases, edges, and normal scrolling outside.
Existing capsule keyboard and conversation-wheel scenarios remain required.
These synthetic visible-window checks do not replace live-server or other-platform
acceptance.

Unknown provider names stay plain text; removal uses the exact confirmed own
reaction identity. Pending mutations disable repeated toggles, and an uncertain
result offers a confirmation-only status check. Picker acceptance is bound to its
original owner and conversation. Complete participant metadata displays overlapping
20px initial avatars with verified-directory names or a UUID-prefix fallback;
partial metadata retains the count. Names, tooltips and accessible labels cannot
interpret markup. Actual avatar resources, complete keyboard/accessibility parity
and matched visual acceptance remain open. Encrypted-message reactions use metadata
without exposing the body.

The source picker metadata and four unchanged SVG assets are generated from the
exact desktop-pinned official archive. Run the provenance check without executing
package code:

```sh
python3 packages/native/tools/generate-emoji-picker.py --archive /path/to/emoji-picker-react-4.19.1.tgz --check
```

The generator verifies the archive, lockfile integrity, individual source files and
wire catalog, then checks deterministic resources and the bundled MIT notice.
The build does not fetch an emoji image service or embed a React runtime.

A closed selected topic hides and disables the composer; its draft survives
verified realtime reopening. The source-style prompt opens a one-item menu, then
the verified reopen action performs one toggle POST and canonical topic GET.
Visible mouse/keyboard and failed-confirmation regressions check pending gating,
retained drafts and the absence of a repeated toggle after uncertain confirmation.

The same FileClient exposes a C++-only `downloadBytes` mode with a fixed 25 MiB
payload-length cap and no temporary disk destination. It first validates metadata,
then exact binary size and optional checksum through the same authenticated UUID
transport. A cold result costs one metadata plus one binary GET (the source avatar
loader uses a direct binary GET). Metadata failure cannot fall through to download.
Cancel, owner-generation replacement and deadlines complete once; destruction
suppresses completion. This is a per-operation payload bound, not a global RSS or
concurrency bound. The shared AvatarImages service bounds demand to 4096 leases,
64 retained 128px thumbnails, two network/decode payload slots and one serial
decoder. Its thumbnail map is at most 4 MiB; scratch/full decoded images and GPU
memory are separate. It publishes cache-only image-provider URLs and clears demand
on actual owner/API generation changes, without a new disk store or schema.

The actual Main binds this service to uploaded profile, Direct sidebar/header and
peer-message images, retaining existing initial/lock fallbacks and circle sizes.
The child releases its exact lease on reference/scope/visibility changes and
reads URLs only on revisions. It disables Qt's separate URL cache. Static PNG,
JPEG, GIF and WebP are supported; animation, external avatar URNs, complete loading
phase/failure recovery and full shell remain open. Static presence/view-only
profile labels are checked in [presence view checks](provenance/presence-main-checks.json);
manual editing/reporting and typing remain open. Local real-window
checks and raw matched Source captures are recorded in
[rendered-avatar checks](provenance/avatar-main-checks.json).

[FileClient](../packages/native/src/file-client.cpp) uploads nonempty files up to
25 MiB through authenticated multipart requests. It validates returned metadata,
streams downloads to an atomic local destination, and enforces size/checksum and
credential-generation boundaries. The composer chooses files through OpenFiles;
file/image/video links use SaveFile. Picker acceptance is bound to its original
owner and conversation, and save acceptance to its owner. Completion notices are
plain text. Preview/editing, numeric progress, cancellation/retry controls and
actual native picker/portal behavior require further work and acceptance.

Offline recovery, encryption, external providers, calls, notifications and the
remaining desktop integrations are tracked in the parity checklist.

## Verification

The `/workspace/icons` resources are prepared at build time with a proportional
transparent viewBox margin on each side. The preparation keeps the intrinsic
size and aspect ratio and leaves the pinned source assets intact. The margin
gives Qt's texture filtering room at fractional positions during layout and
scrolling. The `native-native-design` test renders the packaged SVG set at
16, 24 and 36 px.

```sh
ctest --test-dir packages/native/build --output-on-failure
/usr/lib/qt6/bin/qmllint packages/native/qml/*.qml
git diff --check
```

### Controller suite selectors

The old `native-native-controller` CTest entry is now 24 functional suites labeled
`controller`. The default Linux inventory grew from 61 to 84 groups. Run
`ctest --test-dir packages/native/build -N -L controller` to list them or
`ctest --test-dir packages/native/build -L controller -j4 --output-on-failure` to
run them. The full gate covers every registered group. A toolkit that previously
selected `^native-native-controller$` can use `-L controller` for the same scenarios.
The portable toolkit discovers these names through CTest. Its
`native-toolkit.py tests --build BUILD_DIR --regex "^native-controller-"`
selection lists all 24 groups. The additional clipboard preload cases retain their
existing CTest names.

Each area below is both its source-file and executable suffix. For example,
`native-controller-inbox-test -functions` lists the inbox cases. Pass an old
QtTest function or `function:row` selector unchanged to its area's executable.
Find a case from an older feature document with
`git grep -l 'void mentionRankOrdersConversationContext(' -- 'packages/native/tests/native-controller-*-test.cpp'`,
substituting the function name. At migration the Linux `-datatags` inventories
contained the same 1,691 function/data-row entries across all 24 executables.

| Test areas | Coverage |
| --- | --- |
| `navigation`, `history`, `inbox`, `sidebar` | Startup, deep links, realtime history, cache, read markers, folders and archive |
| `channels`, `encrypted-channels`, `direct-chat`, `topics` | Chat and topic creation, membership and recovery |
| `profiles`, `sessions`, `keys` | Identity, authentication, switching accounts and key management |
| `replies`, `mentions`, `outbox`, `reactions`, `polls`, `forward` | Composition, durable sending and message interactions |
| `transfers`, `media` | Attachments, clipboard, downloads and the media viewer |
| `activity`, `feed`, `notifications`, `calls`, `diagnostics` | Cross-chat views, desktop notifications, call integration and diagnostics |

The shared HTTP fixture and certificate lifecycle live in
`packages/native/tests/support/native-test-harness.h`. Feature-specific fixtures
are beside that file or in their owning suite. CTest serializes suites using the
desktop clipboard or window focus with its existing `xdisplay` lock.

Tests use synthetic fixtures. Physical HTTP tests permit only loopback addresses
through an explicit C++ test constructor option; the application uses HTTPS-only
defaults. Saved-session tests inject a narrow HTTPS request executor and fake
credential backend without relaxing production TLS or writing real OS secrets.
The vault tests check key ownership, disabled plaintext fallback, serialized
save/forget and rotation. Preferences tests recreate the settings object and
exercise Qt style-hint changes and separate owner restoration.

Geometry oracles pin the source design only where values are font-independent
(fixed pixel sizes, spacing and radii). Values that follow the resolved UI font -
wrapped line counts, line heights and text-sized widths - are derived at runtime
or checked within small documented tolerances, so the suite is portable across
host font stacks (issue #16). The reference window-test stand is a bare Xvnc
session at 1440x900 with a panel-less window manager.

The topic-open watchdog resolves sidebar items by their logical object name
after its readiness wait. A topic update or cache revalidation can replace a
delegate during that wait, so retaining the earlier raw item pointer is unsafe.
`topicClickResolvesTheCurrentDelegateAfterReadinessWait` schedules a real
`topic.updated` event during the wait and requires the replacement delegate to
receive the click. Pointer-based test clicks guard item lifetime and fail clearly
if their target disappears.

This covers the test-helper crash tracked in issue #211. It does not establish a
product crash fix or resolve the topic-opening livelock in issue #141. The
watchdog still relaunches a crashed child once, rejects a silent child, and
checks every monitor report for responsiveness, settled geometry and bounded
memory.

The two encrypted-read test binaries share one source file. CTest runs the core
suite through `native-e2ee-read-test` and the visible slice through
`native-e2ee-ui-test` with an explicit function list. Running
`native-e2ee-ui-test` unfiltered executes both suites sequentially in one
process (274 core plus 140 UI rows, measured 893 seconds on the reference
GPU-less stand), so budget about 900 seconds or scope the run with
`-functions`. A timeout kill during such a run prints no further result and
only looks like a stall after the last printed PASS; it is not test-order
coupling (issue #17).

### Linux pull-request and release gates

On Linux each CTest group carries exactly one display label. List the groups
with `ctest --test-dir build/headless -N -L headless` or `-L gui`. For the
same display-free gate as pull requests, run from the repository root:

```sh
cmake -S packages/native -B build/headless -G Ninja -DBUILD_TESTING=ON -DWORKSPACE_NATIVE_QUICK_GATE=ON
cmake --build build/headless --target native-headless-tests --parallel
env -u DISPLAY -u WAYLAND_DISPLAY QT_QPA_PLATFORM=offscreen QTEST_FATAL_FAIL=1 \
  QTEST_DISABLE_CORE_DUMP=1 dbus-run-session -- \
  ctest --test-dir build/headless -LE gui --parallel 12 --stop-on-failure --output-on-failure
```

Pull requests build the 24 controller suites on one runner and the other headless
groups on a second runner. The `quick-linux` check reports their combined result.
The local command above runs both sets together. The quick gate divides each
of the history and channel controller suites between two processes. It runs the
encrypted-read cases in ten processes. Each process receives complete functions
from the QtTest inventory, including every data row. CTest reserves one worker
slot per process. The two 100 ms encrypted-read responsiveness checks run in a
separate group with exclusive access.
The Linux workflow completes the package check, then the headless checks, then
the full build and its shards. A failed stage blocks later work. GitHub cancels
queued and running jobs in the same failed matrix. The two Linux verdict jobs
can still report failures for the merge queue. On a release tag, macOS packaging
starts after the Linux package check passes. Windows and live Wayland run in
separate workflows.

CTest stops scheduling groups on the first failure and waits for active groups
to finish. Qt Test ends the failing executable at the first failed case. The
full gate exits on a GUI failure before it starts the remaining groups.

The full configuration runs the original suites and retains the shared-display
locks. On pull requests, master pushes and merge groups, CI builds the full Release tree once
and uses the [same workflow artifact](decisions/0012-linux-full-gate-build.md)
in all six test shards. Each shard restores it at the original build path for
CTest and starts its own desktop session. If the artifact has expired, rerun
all jobs to rebuild it. Before tagging, run the full gate on the intended
release commit. The manual **Linux release artifacts** workflow runs it on a
private display. A
locally configured full build can use
`bash packages/native/tests/full-linux-gate.sh BUILD_DIR` on a host with
Xvnc, Openbox, xauth, x11-utils, PulseAudio with a synthetic microphone, the Qt WebEngine and WebChannel QML modules, Mesa, Noto Color Emoji, the Qt GTK platform theme
and the GTK desktop portal.
Tag builds reuse the master push's full-gate verdict for the same commit: the
publish workflow waits for that push's package-linux and full-gate-linux checks
by matching the Actions workflow run's check-suite ID to the commit's checks.
Each matching master push must finish with both checks green. A visible failed
check blocks publication. If the listings stay incomplete or the checks are
still pending at the deadline, the tag build runs the full gate itself. The gate uses a
1440×900 display and Mesa software OpenGL for pixel checks. The GTK3
platform theme and portal provide system color schemes and keyboard activation.
Controller fixtures receive a separate session bus so they can own their synthetic
desktop service names.
Release publication also requires the signed macOS ZIPs to pass the package
checks on Apple Silicon and Intel. [macOS release](NATIVE_DESKTOP_PLATFORM_PACKAGING.md#macos-release)

### GitHub merge queue

The Linux workflow accepts `merge_group.checks_requested`. GitHub supplies
the merge-group commit and temporary ref, which the standard checkout step
uses for the package build, both headless suites and all six full-gate shards.
The required `package-linux` and `full-gate-linux` checks report against that
commit. Only the one-day build tree used to run the shards is uploaded for a
merge group. Package archives and release publication keep their existing
push, dispatch and tag conditions.

Enable the queue after this workflow is on `master`. An administrator enables
**Require merge queue** for the exact `master` branch and retains the required
status contexts. The maintainer can then choose **Merge when ready** on an
approved PR or use `gh pr merge NUMBER --repo exordos/workspace_native`
without a merge strategy. A required queue sends the PR through the composed
revision checks. If several queued PRs pass alone but fail together, inspect
the failed merge-group run and GitHub's queue removal reason before requeueing.

The implementer's digest can read the queue ordering directly. This read-only
query returns each PR number, position and state in the batch. A null
`mergeQueue` means the branch has no active queue configuration.

```sh
gh api graphql -f query='
  { repository(owner:"exordos", name:"workspace_native") {
    mergeQueue(branch:"master") {
      entries(first:100) { nodes { position state pullRequest { number } } }
    }
  } }'
```

To verify activation, enqueue two eligible PRs and inspect the
`merge_group` workflow runs. Confirm GitHub requested both required checks on
the composed revision and will only advance the branch once they succeed.
[GitHub merge queue setup](https://docs.github.com/en/repositories/configuring-branches-and-merges-in-your-repository/configuring-pull-request-merges/managing-a-merge-queue)

### Updater metadata transport

The updater's real-wire Linux regressions use separate QCore drivers with Node's
built-in TLS/HTTP2 server, Python 3 and the `openssl` command. The verified kit is
Qt 6.10.2 with Node 22. Each case generates its own short-lived CA and server key,
uses strict certificate/hostname validation, and removes its private XDG/temp/key
state. `HOME` is preserved. No Workspace account or external endpoint is used.

```sh
cmake --build packages/native/build --target \
  native-updater-test native-updater-http2-recovery-driver \
  native-updater-http2-controls-driver --parallel 3
ctest --test-dir packages/native/build \
  -R '^native-updater(-http2-.*)?$' --output-on-failure -j 1
```

The 18 HTTP2 controls cover real pre-header connection loss and one recovery,
two-failure termination, a new explicit Check resetting that allowance, HTTP
403/404/429/503, schema/TLS/post-header/HTTP1 errors, cancellation/destruction/new
operation fences, the unchanged total deadline, IPv4/IPv6 admission and the
metadata-only fixture/download boundary. They observe real replies, public state
and actual connection/stream IDs; they do not inject fake replies or complete
private operations. The pre-header public `Http2WasUsed` attribute can be absent,
so actual negotiated ALPN is a separate required witness.

The separate QCore wrappers retain and require the exact known Qt warning pairs
for deliberate h2 connection closures; any additional or missing warning fails.
The existing `native-updater-test` warning policy remains strict. Raw logs and
safe receipts are retained in the build directory's `Testing/updater-h2` folder.
The Linux release job builds/runs this additional CTest prefix. Current private
RED/GREEN and 18-case results are recorded in
[recovery checks](provenance/updater-http2-recovery-checks.json); they do not replace
the complete updater suite, package or installed public-release acceptance.

An optional platform check uses the actual operating-system secure credential
store. It creates only a unique disposable test key in the application's service,
sends random test bytes to child processes through stdin, verifies process-restart
read and rotation, and deletes the key with a final absence check. It never uses
Workspace credentials. Enable it explicitly in a separate build directory:

```sh
cmake -S packages/native -B packages/native/build-platform -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug -DWORKSPACE_NATIVE_PLATFORM_TESTS=ON
cmake --build packages/native/build-platform --target secure-store-platform-test --parallel 4
ctest --test-dir packages/native/build-platform -R '^native-secure-store-platform$' --output-on-failure
```

The regular suite uses fake stores and does not require platform permissions.
The optional check must fail if access is unavailable or denied; it cannot silently
substitute a plaintext or in-memory backend. An unlocked-store pass does not prove
locked-store, user-denial, device-restart or live session-restoration behavior.

The first real-store run on the current Linux desktop failed its initial
absence/read preflight with the backend's generic failure classification. There
was no active Secret Service owner, and no test credential write was attempted.
This remains a failed platform check; synthetic vault tests do not override it.

A separate run passed against a real GNOME Keyring 50.0 Secret Service on a
private session bus with disposable credential data. The same production
QtKeychain backend saved bytes, read them in a fresh process, rotated them,
and confirmed deletion. The private service stopped and its data directory was
removed. This confirms that isolated Linux provider path, not the current desktop
session, locked/denied behavior, live Workspace restoration or Windows/macOS stores.

The [instance coordinator](../packages/native/src/native-instance.cpp) uses a
long-lived lock and a local activation socket inside a private preview directory.
A second launch confirms activation of the running instance and exits; it never
replaces a live owner's socket. The socket accepts only a bounded activation
frame. [Process tests](../packages/native/tests/native-instance-test.cpp) cover a
second process, crashed-owner recovery, independent namespaces, malformed traffic,
unavailable directories and a fragmented acknowledgement. The installed current
Linux X11 window also passed minimize/second-launch activation with one surviving
primary process, maximization preserved and clean process exit. URI delivery,
native permissions, other Linux sessions and other operating systems still need
separate acceptance.

The window test opens an actual Qt Quick window. It covers sign-in, project
selection, navigation, send/read-back, remembered-account controls, theme/sidebar
restoration, verified profile metadata, nonblocking credential warnings and masked
accessible names. A two-window scenario checks that inactive history loading and
scrolling, hidden windows and minimization do not post read markers; focus and
visibility restoration advance only the actual visible boundary. File
tests use Qt's visible fallback dialog to choose/upload and save a synthetic file
through real local HTTP transfers. The test executable deliberately disables
platform-native dialogs for deterministic automation; actual OS picker/portal
acceptance remains separate. No test needs production credentials or messages.

Wheel-driven variable-height scenarios check incoming messages while reading
history, an own message arriving through realtime, older-page prepends, tail
following and exact verified local-send behavior. Runtime QML type/reference
warnings fail the window tests rather than being accepted beside passing actions.
Reaction scenarios exercise real local HTTP add/remove, unknown-provider ownership,
uncertain-result checking, encrypted metadata and late picker acceptance after
navigation or sign-out. They also bound the number of actual emoji delegates.
Mouse and keyboard focus checks verify that the profile ring follows keyboard
focus while mouse activation does not leave a ring. Matched component regressions
check bubble width/wrapping, inline metadata, fixed 40px picker cells, the two
1px border insets, the parent context menu remaining open and the absence of a
non-source emoji hover tooltip. Linux picker labels resolve to Liberation Sans;
the source's 30px Noto Color Emoji rule and Qt's calibrated 36px rule paint the
first grinning face at 32×31 pixels in their original captures at scale 1. Other
OS rasterization remains unmeasured. Header/history origin and 16px top padding
are checked independently of fixture wrapper coordinates; peer initial avatars
use the source primary color, 18px semibold text and 48px frame. The
trailing-paragraph boundary covers lists, quotes, fences, tables, headings and a
paragraph following earlier blocks; a hostile clock string cannot introduce HTML.

To capture that synthetic native window without starting a persistent test server:

```sh
CASSI_NATIVE_TEST_SCREENSHOT=/absolute/path/native-preview.png \
  CASSI_NATIVE_TEST_DARK_SCREENSHOT=/absolute/path/native-preview-dark.png \
  packages/native/build/native-window-test realQuickWindowSignsInNavigatesAndSends
```

Both screenshot variables are optional. The dark capture uses the visible account
menu to change appearance, waits for the actual theme change and closes the menu.
Tests inject temporary preferences so captures do not change user settings.
Optional `CASSI_NATIVE_TEST_METRICS` writes dimensions and resolved font information
for the same synthetic message scene to a JSON file.
Optional `CASSI_NATIVE_TEST_REACTION_SCREENSHOT` and
`CASSI_NATIVE_TEST_REACTION_DARK_SCREENSHOT` paths capture the same synthetic scene
with the 320×360 reaction picker open, before the hostile-label renewal fixture.
Optional `CASSI_NATIVE_TEST_MENU_SCREENSHOT` and
`CASSI_NATIVE_TEST_MENU_DARK_SCREENSHOT` capture the message context menu before
opening the full picker. They use the same synthetic identity and message data.
The `savedHistorySurvivesProcessRestartAndRevalidatesBeforeActions` scenario also
accepts `CASSI_NATIVE_TEST_CACHE_SCREENSHOT` and
`CASSI_NATIVE_TEST_CACHE_OFFLINE_SCREENSHOT` paths for saved/updating and failed
revalidation captures. `CASSI_NATIVE_TEST_CACHE_LOG_DIRECTORY` preserves each
child process's QtTest output in an existing artifact directory.

These captures are test artifacts and are not live-service acceptance. Compare them with
the existing client using the same content, viewport, locale, palette, scale and
state before evaluating visual fidelity. Keep run screenshots and logs outside
the product source tree.

The service-readiness UI regression holds an actual HTTPS history response and
admits live messages through the public controller API during its real ready
publication. It checks accepted history, its consumed revision, queued viewport
restoration, closed initial history and the visible new live body separately.
Semantic initialization does not wait for layout completion. The current full
UI138 result and its narrower transport boundary are recorded in
[semantic readiness checks](provenance/service-semantic-readiness-checks.json).


## Profile geometry regression

The synthetic three-line profile at 1440x900/DPR1 has a 76.5px top bar,
59.5px profile control at y8, 20/13.75/13.75px name/status/email line boxes and
36px avatar at y19.75. The control explicitly sets 6px horizontal/vertical
padding; a style's horizontal padding otherwise overrides the generic padding
and clips the email. Plain Row/Column positioners and unrounded center anchors
retain these fractional values. Actual independent height and truncation REDs,
the preserved first fractional-center failure and the unchanged passing oracles
are in [profile geometry checks](provenance/profile-geometry-checks.json).
The full Window237 passed on the visible Wayland/default OpenGL desktop.
Font glyph width/raster, body wrapping, full shell/runtime state and platform
acceptance remain separate work.


## Own status action boundary

`ownStatus` exposes confirmed raw text/Unicode emoji, deliberate Away and the
current explicit update's pending/error facts. `saveOwnStatus` makes one owned
presence action; canonical User admission precedes confirmed publication. It
does not synthesize realtime envelopes or optimistically replace profile data.
The existing preferences store holds deliberate Away per creation owner; pure
QML getters perform no settings/network/disk work. `ownStatusContextKey` covers
authenticated owner plus actual transport generation, independently of the HTTPS
Vault key and ordinary chat navigation. HTTP, response identity, older/newer
presence, reentrant cancellation, real reauthentication/logout and owner reuse
are covered locally. The malformed UTF16 truncation boundary fails locally and
does not claim Source wire equivalence for an isolated surrogate.
The editor and complete live/platform acceptance remain separate from these
[C++ capability checks](provenance/own-status-capability-checks.json).


## Rendered own status editor

The account menu opens an owned modal status editor. The dialog keeps raw draft
text/emoji and deliberate Away locally until one explicit save. A held request
disables duplicate save, cancel and clear; a failed response retains the draft
and exposes an accessible, dismissible notice. Context loss closes both dialog
and notice, resets the draft and releases the picker. The status modal also
suppresses visible history read markers.

Content-derived geometry reproduces the pinned component's border inset, line
boxes, input size and footer padding. The inactive picker frame leaves no layout
gap. The existing reaction picker keeps skin tones enabled by default; the status
caller disables them. The private six-state capture harness is not shipped.
Actual initial REDs, first QML load failure, eight measured geometry REDs, focused
checks and full Window250 are bound in
[status editor checks](provenance/own-status-editor-checks.json). Remaining picker,
shadow/focus/raster and full Linux/live acceptance are explicitly outside this
milestone.


Clear alone sets the local `disabledTextOpacity` to 1, matching the pinned plain
Clear button. Other status buttons retain their default 0.5 disabled text. The
regression derives glyph pixels from the actual baseline frame and compares the
same box, caption, font and background during one real held presence POST. It
also requires Clear to be disabled and unhovered/unfocused in both frames. This
is a paint check, not an opacity-property inference or complete glyph comparison.
The actual RED/GREEN witnesses and focused scope are in
[Clear paint checks](provenance/clear-status-paint-checks.json).


## Responsive status emoji picker

`NativeReactionPicker` derives columns from its actual 40px grid cells. The
ordinary 320px reaction caller remains seven columns; the wider status caller
uses nine. Heading cells, padding rows, visible category and Arrow strides share
that derived count. `previewEnabled` defaults false and instantiates its footer
only when enabled by the status caller. The caller also focuses search when the
real Loader completes. Fully visible hover and keyboard navigation focus the
actual emoji Button; late current delegates use the existing current-item event,
without forced layout or a new timer.

The Source45px preview layout overflows its span. On this Linux/Noto renderer,
font45 painted40x38; font54 painted49x47 and failed the unchanged ENheight oracle.
Measured font53 with left alignment paints47x45, within the original one-pixel
Source48x45/46 footprint tolerance. The45px layout/line box is preserved; other
platforms keep45 pending their own measured acceptance. The raw-image mask stops
before caption text to avoid counting LCD fringes as emoji. Search uses16px.
No complete glyph/AA equivalence is inferred from these bounds.

Actual initial REDs, first build/teardown/font candidate failures, the earlier
unexplained initial-open observation, full Window265 and raw component captures
are in [status picker checks](provenance/status-picker-checks.json). Private
measurement and diagnostic cases are not checked into the normal test inventory.
Scrollbar/shadow/spinner/full-shell and live/platform acceptance remain separate.

## Window restore keeps the conversation tail and the reading anchor

Resizing the message viewport re-flows wrapped rows; the message list now runs
its existing viewport capture/restore lifecycle on every size change so a
tail-following conversation keeps the latest message visible and an older-history
reader keeps its anchor, matching the web reference resize observer. See
[window restore tail anchor](NATIVE_DESKTOP_WINDOW_RESTORE_TAIL.md).
