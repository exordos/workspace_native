cmake_minimum_required(VERSION 3.24)
project(WorkspaceNative VERSION 0.89.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
include(CTest)
include(GNUInstallDirs)
if(UNIX AND NOT APPLE)
    # Distribution Qt libraries may have no RPATH. Bundle deployment must be able
    # to add one, including to the copied libraries' transitive dependencies.
    find_program(WORKSPACE_NATIVE_PATCHELF_EXECUTABLE patchelf REQUIRED)
    set(QT_DEPLOY_USE_PATCHELF ON)
endif()
find_package(Qt6 6.10 REQUIRED COMPONENTS Core Concurrent Gui Widgets Network Qml Quick QuickControls2 QuickDialogs2 Svg WebSockets Sql DBus Multimedia)
find_package(Qt6Keychain REQUIRED)
find_package(md4c CONFIG REQUIRED)
find_package(OpenSSL 3.2 REQUIRED COMPONENTS Crypto SSL)
# HEIC previews (#638): REQUIRED on Linux, the only shipping platform; the
# desktop-platform-packages jobs provision it like md4c (open item in
# docs/NATIVE_DESKTOP_HEIC_PREVIEWS.md), so non-Linux stays QUIET.
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(LIBHEIF QUIET IMPORTED_TARGET libheif)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT TARGET PkgConfig::LIBHEIF)
    message(FATAL_ERROR
        "libheif development package is required on Linux (HEIC previews #638): "
        "install libheif-dev (with libheif-plugin-libde265 for HEVC decoding)")
endif()
# Packaging of the HEVC decoder: Ubuntu keeps libheif's codec plugins in a
# separate directory and dlopens them at runtime, so Qt's ELF deployment never
# sees them. The package must ship the libde265 plugin plus its runtime library
# under lib/heif-plugins; heif-preview.cpp loads that tree first and the
# installed-runtime probe decodes a HEVC fixture to prove it works. Missing
# plugin fails configure on Linux for the same reason libheif itself does.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_file(WORKSPACE_NATIVE_HEIF_PLUGIN_LIBRARY libheif-libde265.so
        PATHS "/usr/lib/${CMAKE_LIBRARY_ARCHITECTURE}/libheif/plugins"
              /usr/lib/x86_64-linux-gnu/libheif/plugins
              /usr/local/lib/libheif/plugins
        NO_DEFAULT_PATH)
    if(NOT WORKSPACE_NATIVE_HEIF_PLUGIN_LIBRARY)
        message(FATAL_ERROR
            "libheif's libde265 plugin is required on Linux (HEIC previews #638): "
            "install libheif-plugin-libde265")
    endif()
    get_filename_component(heif_plugin_dir "${WORKSPACE_NATIVE_HEIF_PLUGIN_LIBRARY}" DIRECTORY)
    get_filename_component(heif_plugin_dir "${heif_plugin_dir}" DIRECTORY)
    get_filename_component(WORKSPACE_NATIVE_DE265_DIRECTORY "${heif_plugin_dir}" DIRECTORY)
    file(GLOB WORKSPACE_NATIVE_DE265_LIBRARIES "${WORKSPACE_NATIVE_DE265_DIRECTORY}/libde265.so.0*")
    if(NOT WORKSPACE_NATIVE_DE265_LIBRARIES)
        message(FATAL_ERROR
            "libde265 runtime library is required next to the libheif plugin (HEIC previews #638): "
            "install libde265-0")
    endif()
endif()
qt_standard_project_setup(REQUIRES 6.8)

if(WIN32 OR APPLE)
    if(APPLE)
        enable_language(OBJCXX)
        add_library(workspace-native-platform-shell STATIC
            src/native-platform-shell-macos.mm src/native-notifications-macos.mm)
        set_target_properties(workspace-native-platform-shell PROPERTIES
            OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
        target_compile_options(workspace-native-platform-shell PRIVATE -fobjc-arc)
        target_link_libraries(workspace-native-platform-shell PRIVATE
            "-framework AppKit" "-framework UserNotifications")
    else()
        add_library(workspace-native-platform-shell STATIC src/native-platform-shell-windows.cpp)
        target_link_libraries(workspace-native-platform-shell PRIVATE ole32 uuid user32)
    endif()
    target_link_libraries(workspace-native-platform-shell PUBLIC Qt6::Gui)
endif()

add_library(workspace-native-support STATIC src/support/support-report.cpp src/support/support-report.h)
target_include_directories(workspace-native-support PUBLIC src)
target_compile_definitions(workspace-native-support PRIVATE WORKSPACE_NATIVE_VERSION="${PROJECT_VERSION}")
target_link_libraries(workspace-native-support PUBLIC Qt6::Core PRIVATE Qt6::Concurrent)

add_library(workspace-message-time STATIC
    src/messages/time/message-time.cpp src/messages/time/message-time.h)
target_link_libraries(workspace-message-time PUBLIC Qt6::Core)

# #1440: the macOS toolchain hard-errors on brace-narrowing (qsizetype -> int);
# GCC only warns. Widen the gate on this TU so the Linux CI rejects the class
# the same way macOS does. Scoped to this TU (audit bounded); the tag
# workflow's macOS job covers the rest.
# Issue #1444: the flag is attached per compiler id because MSVC has no
# -Werror equivalent (brace narrowing is already a hard error there) and does
# not accept the GNU/Clang flag spellings.
set_source_files_properties(src/native-compose-editor.cpp PROPERTIES
    COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU>:-Werror=narrowing>$<$<CXX_COMPILER_ID:AppleClang,Clang>:-Werror=c++11-narrowing>")
add_library(workspace-native-core STATIC
    src/api-client.cpp src/api-client.h
    src/heif-preview.cpp src/heif-preview.h
    src/domain.cpp src/domain.h
    src/workspace-reference.cpp src/workspace-reference.h
    src/file-client.cpp src/file-client.h src/file-download-staging.h
    src/native-markdown.cpp src/native-markdown.h src/native-spoilers.cpp src/native-spoilers.h
    src/sticker-catalog.cpp src/sticker-catalog.h
    src/sticker-media.cpp src/sticker-media.h
    src/native-deeplink.cpp src/native-deeplink.h
    src/native-chat-crypto.cpp src/native-chat-crypto.h
    src/native-chat-key-vault.cpp src/native-chat-key-vault.h
    src/native-external-accounts.cpp src/native-external-accounts.h
    src/native-external-provider-admin.cpp src/native-external-provider-admin.h
    src/native-preferences.cpp src/native-preferences.h
    src/native-auth-guard.cpp src/native-auth-guard.h
    src/native-instance.cpp src/native-instance.h
    src/native-logging.cpp src/native-logging.h
    src/native-diagnostics.cpp src/native-diagnostics.h
    src/native-updater.cpp src/native-updater.h
    src/native-updater-taskbar.cpp src/native-updater-taskbar.h
    src/native-cache.cpp src/native-cache.h
    src/native-cache-service.cpp src/native-cache-service.h
    src/native-draft-store.cpp src/native-draft-store.h
    src/native-draft-service.cpp src/native-draft-service.h
    src/native-drafts.cpp src/native-drafts.h
    src/native-notifications.cpp src/native-notifications.h
    src/call/jitsi-call.cpp src/call/jitsi-call.h
    src/call/display-capture-policy.cpp src/call/display-capture-policy.h
    src/call/screen-share-source-picker.cpp src/call/screen-share-source-picker.h
    src/call/native-call-store.cpp src/call/native-call-store.h
    src/call/native-call-window.cpp src/call/native-call-window.h
    src/call/incoming-call.cpp src/call/incoming-call.h
    src/call/incoming-call-lifecycle.cpp src/call/incoming-call-lifecycle.h
    src/native-call-bridge.cpp src/native-call-bridge.h
    src/media-viewer.cpp src/media-viewer.h
    src/chat-background.cpp src/chat-background.h
    src/session.cpp src/session.h
    src/session-vault.cpp src/session-vault.h
    src/workspace-sessions.cpp src/workspace-sessions.h
    src/realtime-client.cpp src/realtime-client.h
    src/native-realtime-cursor-store.cpp src/native-realtime-cursor-store.h
    src/power-watcher.cpp src/power-watcher.h
    src/native-call-awareness.cpp src/native-call-awareness.h
    src/native-controller.cpp src/native-controller.h src/native-outgoing.cpp
    src/gui-phase-trace.cpp src/gui-phase-trace.h
    src/native-hotkeys.cpp src/native-hotkeys.h
    src/composer-references.cpp
    src/mail-store.cpp src/mail-store.h
    src/mail-text-submission.cpp src/mail-text-submission.h
    src/mail-remote-images.cpp src/mail-remote-images.h
    src/sticker-picker-catalog.cpp src/sticker-picker-catalog.h)
target_include_directories(workspace-native-core PUBLIC src "${CMAKE_CURRENT_BINARY_DIR}/gen")
# Incoming invite UI variant, the native counterpart of the reference
# VITE_CALL_INCOMING_MODAL_VARIANT build flag (shared/lib/env.ts:132-135):
# "large" (default) or "compact"; invalid values fall back to "large" at
# runtime through resolveIncomingCallVariant.
set(WORKSPACE_CALL_INCOMING_MODAL_VARIANT "large" CACHE STRING
    "Incoming call invite UI variant: large | compact (invalid falls back to large)")
target_compile_definitions(workspace-native-core PRIVATE
    WORKSPACE_NATIVE_CALL_INCOMING_VARIANT="${WORKSPACE_CALL_INCOMING_MODAL_VARIANT}")
target_link_libraries(workspace-native-core PUBLIC Qt6::Core Qt6::Gui Qt6::Network Qt6::WebSockets Qt6::Sql Qt6::DBus)
target_link_libraries(workspace-native-core PRIVATE workspace-message-time Qt6::Concurrent Qt6::Multimedia Qt6Keychain::Qt6Keychain md4c::md4c-html OpenSSL::Crypto)
if(TARGET PkgConfig::LIBHEIF)
    target_link_libraries(workspace-native-core PRIVATE PkgConfig::LIBHEIF)
    target_compile_definitions(workspace-native-core PRIVATE WORKSPACE_NATIVE_WITH_LIBHEIF)
    if(UNIX AND NOT APPLE)
        # #670 finding 2: the packaged plugin tree is installed under
        # ${CMAKE_INSTALL_LIBDIR}/heif-plugins; the loader must search the
        # SAME directory the packaging hunk writes to, so the bin-relative
        # path is compiled from the configured layout (lib, lib64, ...).
        file(RELATIVE_PATH native_heif_plugins_relative
            "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}"
            "${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_LIBDIR}/heif-plugins")
        target_compile_definitions(workspace-native-core PRIVATE
            WORKSPACE_NATIVE_HEIF_PLUGINS_SUBDIR="${native_heif_plugins_relative}")
    endif()
endif()
if(WIN32)
    target_link_libraries(workspace-native-core PRIVATE advapi32)
endif()
# The notification attention adapter asks the window manager for attention
# over raw xcb on Linux; without the headers it degrades to a silent no-op.
include(CheckIncludeFileCXX)
check_include_file_cxx(xcb/xcb.h WORKSPACE_NATIVE_HAVE_XCB)
if(WORKSPACE_NATIVE_HAVE_XCB AND UNIX AND NOT APPLE)
    target_compile_definitions(workspace-native-core PRIVATE WORKSPACE_NATIVE_HAVE_XCB=1)
    target_link_libraries(workspace-native-core PRIVATE xcb)
endif()
qt_add_resources(workspace-native-core native_emoji PREFIX /workspace/data BASE resources
    FILES resources/unicode_emoji.json resources/emoji_picker.json
        resources/emoji_picker_navigation.svg resources/emoji_picker_search.svg
        resources/emoji_picker_clear.svg resources/emoji_picker_triangle.svg)
# Poll base font bundled from the reference (#1507, reference
# features/polls/fonts/montserrat-regular.ttf at fa6eb9f6, OFL text kept
# beside it): native_fonts ships the face and its license in the core
# library so every UI-embedding binary (app, window tests) registers it.
qt_add_resources(workspace-native-core native_fonts PREFIX /workspace/fonts BASE resources
    FILES resources/montserrat-regular.ttf resources/montserrat.LICENSE)

add_library(workspace-native-ui STATIC src/native-app.cpp src/native-app.h
    src/avatar-images.cpp src/avatar-images.h src/native-image-input.h
    src/native-message-dust.cpp src/native-message-dust.h
    src/native-message-typography.cpp src/native-message-typography.h
    src/native-font-features.cpp src/native-font-features.h
    src/native-compose-editor.cpp src/native-compose-editor.h
    src/message-images.cpp src/message-images.h
    src/masked-icons.cpp src/masked-icons.h)
target_link_libraries(workspace-native-ui PUBLIC workspace-native-support workspace-native-core Qt6::Quick Qt6::QuickControls2 Qt6::QuickDialogs2 Qt6::Multimedia Qt6::Svg)
option(WORKSPACE_NATIVE_CALLS_NAV "Show Calls in the main window section bar" OFF)
target_compile_definitions(workspace-native-ui PRIVATE WORKSPACE_NATIVE_CALLS_NAV=$<BOOL:${WORKSPACE_NATIVE_CALLS_NAV}>)

add_library(workspace-native-desktop STATIC src/native-desktop.cpp src/native-desktop.h)
target_include_directories(workspace-native-desktop PUBLIC src)
target_link_libraries(workspace-native-desktop PUBLIC Qt6::Widgets)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_link_libraries(workspace-native-desktop PRIVATE Qt6::DBus)
endif()
if(TARGET workspace-native-platform-shell)
    target_link_libraries(workspace-native-core PRIVATE workspace-native-platform-shell)
    target_link_libraries(workspace-native-desktop PRIVATE workspace-native-platform-shell)
endif()
if(APPLE)
    set(native_dock_icons ../electron/resources/dock-icon.png ../electron/resources/dock-icon-unread.png)
endif()
qt_add_resources(workspace-native-desktop native_tray PREFIX /workspace/tray
    BASE ../electron/resources FILES
        ../electron/resources/tray-icon-linux.png ../electron/resources/tray-icon-linux-unread.png
        ../electron/resources/tray-icon-mac.png ../electron/resources/tray-icon-mac-unread.png
        ../electron/resources/tray-icon.png ../electron/resources/tray-icon-unread.png
        ${native_dock_icons})
get_target_property(native_qmake Qt6::qmake IMPORTED_LOCATION)
get_filename_component(native_qt_tools "${native_qmake}" DIRECTORY)
find_program(WORKSPACE_NATIVE_LRELEASE NAMES lrelease-qt6 lrelease6 lrelease
    HINTS "${native_qt_tools}" /usr/lib/qt6/bin REQUIRED)
set(native_ru_qm "${CMAKE_CURRENT_BINARY_DIR}/translations/workspace_ru.qm")
add_custom_command(OUTPUT "${native_ru_qm}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/translations"
    COMMAND "${WORKSPACE_NATIVE_LRELEASE}" "${CMAKE_CURRENT_SOURCE_DIR}/translations/workspace_ru.ts"
        -qm "${native_ru_qm}"
    DEPENDS translations/workspace_ru.ts VERBATIM)
set_source_files_properties("${native_ru_qm}" PROPERTIES GENERATED TRUE)
qt_add_resources(workspace-native-ui native_translations PREFIX /workspace/i18n
    BASE "${CMAKE_CURRENT_BINARY_DIR}/translations" FILES "${native_ru_qm}")
# Licenses page dataset (issue #46, docs/NATIVE_DESKTOP_LICENSES.md): the
# native client's own third-party dependencies, generated deterministically at
# build time by scripts/collect-native-licenses.py (release-notes.py
# precedent). tests/licenses-dataset-test.py guards shape and determinism as a
# direct python check; it is not a CTest group so the group count stays stable.
find_program(WORKSPACE_NATIVE_PYTHON3 NAMES python3 REQUIRED)
set(native_sound_dir "${CMAKE_CURRENT_BINARY_DIR}/notification-sounds")
set(native_sounds)
foreach(preset default subtle digital glass pulse)
    list(APPEND native_sounds "${native_sound_dir}/${preset}.wav")
endforeach()
add_custom_command(OUTPUT ${native_sounds}
    COMMAND "${WORKSPACE_NATIVE_PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/generate-notification-sounds.py" "${native_sound_dir}"
    DEPENDS scripts/generate-notification-sounds.py VERBATIM)
set_source_files_properties(${native_sounds} PROPERTIES GENERATED TRUE)
qt_add_resources(workspace-native-ui native_sounds PREFIX /workspace/sounds
    BASE "${native_sound_dir}" FILES ${native_sounds})
find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(native_md4c QUIET md4c)
endif()
set(native_md4c_license)
if(native_md4c_VERSION)
    set(native_md4c_license --component "md4c=${native_md4c_VERSION}")
endif()
set(native_libheif_license)
if(LIBHEIF_VERSION)
    set(native_libheif_license --component "libheif=${LIBHEIF_VERSION}")
endif()
set(native_licenses_json "${CMAKE_CURRENT_BINARY_DIR}/licenses/licenses.json")
add_custom_command(OUTPUT "${native_licenses_json}"
    COMMAND "${WORKSPACE_NATIVE_PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/collect-native-licenses.py"
        --out "${native_licenses_json}" --qt-sqlite
        --component "qt6-base=${Qt6Core_VERSION}" --component "qt6-declarative=${Qt6Qml_VERSION}"
        --component "qt6-multimedia=${Qt6Multimedia_VERSION}" --component "qt6-svg=${Qt6Svg_VERSION}"
        --component "qt6-websockets=${Qt6WebSockets_VERSION}" --component "qtkeychain=${Qt6Keychain_VERSION}"
        --component "openssl=${OPENSSL_VERSION}" ${native_md4c_license} ${native_libheif_license}
        --component "montserrat=9.000"
    DEPENDS scripts/collect-native-licenses.py VERBATIM)
set_source_files_properties("${native_licenses_json}" PROPERTIES GENERATED TRUE)
qt_add_resources(workspace-native-ui native_licenses PREFIX /workspace/licenses
    BASE "${CMAKE_CURRENT_BINARY_DIR}/licenses" FILES "${native_licenses_json}")
# Live external-API handshake scripts the embed view injects (issue #162
# round 4): the Qt WebChannel JS API (vendored qwebchannel.js) plus the
# in-page glue mapping meeting-frame events onto the embed bridge.
qt_add_resources(workspace-native-ui native_call_bridge_js PREFIX /workspace/qml
    BASE qml/web FILES qml/web/qwebchannel.js qml/web/workspace-call-events.js)
set(native_qml_files
qml/NativeAccountMenuRow.qml qml/NativeAccountGlyph.qml
    qml/NativeListDivider.qml
qml/NativeExternalAccountBlock.qml
qml/NativeExternalProviderDialog.qml
qml/NativeUpdateInstalledToast.qml
qml/Main.qml qml/NativeTheme.qml qml/NativeIconButton.qml qml/NativeButton.qml qml/NativeField.qml
qml/NativeMessageTextEdit.qml
qml/NativeComboBox.qml qml/NativeDisclosureChevron.qml
qml/NativeSelect.qml qml/NativeAccountPreferences.qml
qml/NativeChatBackgroundPanel.qml
qml/NativeSupportReport.qml
qml/NativeKeyRequests.qml
qml/NativeDownloadCenter.qml
qml/NativeUserSearch.qml
qml/messages/time/MessageTimeView.qml
qml/NativeJitsiCard.qml
qml/NativePollCard.qml
qml/NativePollVoters.qml qml/NativePollVoterPreviews.qml qml/NativePollVoterAvatar.qml
qml/NativeCachedMessageSearch.qml qml/NativeForwardDialog.qml qml/NativeHotkeysDialog.qml qml/NativeShortcutsHelp.qml
qml/NativeCallWindow.qml qml/NativeIncomingCallWindow.qml qml/ShellIconButton.qml qml/NativeCallWebEngineView.qml
qml/NativePollManagementDialog.qml
qml/NativeStickerAdminDialog.qml
qml/NativeQuoteFrame.qml
qml/NativeStickerFrame.qml
qml/SessionSwitcher.qml
    qml/NativeComposerTimePicker.qml qml/NativeComposerSnippets.qml qml/NativeComposerStickerPicker.qml
    qml/NativeReactionPicker.qml qml/NativeQuickReactions.qml qml/NativeAvatarImage.qml qml/NativeAboutDrawer.qml qml/NativeRightDrawer.qml qml/NativeMessageImage.qml qml/NativeQuoteMediaThumbnail.qml qml/NativeMediaViewer.qml qml/NativeDraftsPage.qml qml/NativeMentionsPage.qml qml/NativeStarredPage.qml qml/NativeActivityUnsupportedPage.qml qml/NativeInboxPage.qml qml/NativeFeedPage.qml qml/NativeFavoritesPage.qml qml/NativeCallsPage.qml qml/NativeServicesPage.qml qml/NativeLicensesPage.qml qml/NativeDiagnosticsPage.qml qml/NativeSectionUnavailablePage.qml qml/NativeCalendarPage.qml qml/NativeCalendarWeek.qml qml/NativeCalendarEventDetail.qml qml/NativeCalendarMeetingDialog.qml    qml/NativeMailPage.qml qml/NativeGroupwareAccountDialog.qml qml/NativeMailReader.qml qml/NativeMailHtmlBody.qml qml/NativeMailActions.qml qml/NativeMailSelection.qml qml/NativeMailBatchActions.qml qml/NativeMailComposeDialog.qml qml/NativeMailConnectDialog.qml qml/NativeMailRecipientField.qml qml/NativeMailOutboxSection.qml qml/NativeChannelInfo.qml qml/NativeChannelAvatarActions.qml qml/NativeChannelTopics.qml qml/NativeTopicContextMenu.qml qml/NativeTopicSummary.qml qml/NativeTopicSummarySettingsDialog.qml qml/NativeEncryptedChatInfo.qml qml/NativeUserProfile.qml qml/NativePollDialog.qml qml/NativeDateTimePicker.qml qml/NativeAccountMenu.qml)

foreach(qml_file IN LISTS native_qml_files)
    string(REGEX REPLACE "^qml/" "" qml_name "${qml_file}")
    set_source_files_properties("${qml_file}" PROPERTIES QT_RESOURCE_ALIAS "${qml_name}")
endforeach()
set(native_icons chat_bubble calendar mail files folders folder folder_open profile channels add attach smile
    composer-send composer-expand-content composer-collapse-content composer-minimize composer-bottom-panel-open composer-bottom-panel-close
    composer-add-link composer-format-bold composer-format-italic composer-strikethrough
    composer-list-numbered composer-list-bulleted composer-chat-dashed composer-frame-source
    composer-inline-code composer-visibility composer-chat composer-schedule
    composer-emoji composer-attach-compact attachment-retry attachment-upload-error side_panel phone chevron-down close check
    call_incoming_video_toggle
    zulip-external-account links_compact more build
    reply forward copy pen delete plus star logout search new_window mail_activity_compact home marker_outline selected_bookmark_icon alternate_email drafts_compact archive chat_lock info warning download chevron-right
    # Activity panel expanded list chips and header (#101, docs/NATIVE_DESKTOP_ACTIVITY_PANEL.md).
    mail_activity home_filled marker drafts chevron-up
    at bell bell_off person_add settings
    stylus images photo_camera files border_color links business_center handshake account_circle group
    globe_location_pin schedule calendar_month celebration videos poll send block
    # Session log viewer modal (issue #51, docs/NATIVE_DESKTOP_DIAGNOSTICS_PAGE.md).
    grid dashboard_customize
    # Account drawer rows reuse the Electron glyphs.
    draw lab_profile language logout_compact sentiment_satisfied
    wb_sunny bedtime desktop_windows
    # Sidebar pinned-chat meta glyph (issue #96, docs/NATIVE_DESKTOP_SIDEBAR_ROW_STATES.md).
    pin
    # Sidebar topic notification-mode indicator glyph (issue #97,
    # docs/NATIVE_DESKTOP_SIDEBAR_MUTE_INDICATORS.md).
    topic_follow
    # Video controls bar of the media viewer (issue #731,
    # docs/NATIVE_DESKTOP_VIDEO_PLAYBACK.md). The reference ships browser-native
    # controls, so these Chromium-convention glyphs are new native assets.
    play_arrow pause volume_up volume_off
    # Mail reader action bar (#1244, docs/mail-reader-action-bar.md): the
    # reference report/repeat glyphs and the outlined star the reader toggle
    # uses (star_outline, not the filled star of the selection toolbar).
    report repeat star_outline
    # Mail compose insert toolbar (#1326, docs/NATIVE_DESKTOP_MAIL_COMPOSE_INSERT_TOOLS.md):
    # the reference glyphs for the two always-disabled insert actions.
    composer-add-to-drive composer-calendar-add
    composer-format-underlined composer-format-color composer-arrow-drop-down
    # #1327 mail compose format toolbar slice 3 block-format controls
    # (docs/NATIVE_DESKTOP_MAIL_COMPOSE_EDITOR.md): style/alignment menu
    # glyphs and the indent/list/quote/code button glyphs.
    composer-format-size composer-format-align-center
    composer-format-indent-decrease composer-format-indent-increase
    # Mail list toolbar tune filter menu (issue #1248,
    # reference mail-list-toolbar.ui.tsx:131 Icon name="tune").
    tune)
set(native_icon_sources)
foreach(icon IN LISTS native_icons)
    list(APPEND native_icon_sources "${CMAKE_CURRENT_SOURCE_DIR}/../web/src/shared/assets/icons/${icon}.svg")
endforeach()
# Include feature-specific SVGs in the shared icon preparation.
foreach(icon key-granted key-rejected)
    list(APPEND native_icon_sources "${CMAKE_CURRENT_SOURCE_DIR}/../web/src/features/encrypted-chat-message/assets/${icon}.svg")
endforeach()
foreach(icon instant-mix cached)
    list(APPEND native_icon_sources "${CMAKE_CURRENT_SOURCE_DIR}/../web/src/features/encrypted-chat-info/assets/${icon}.svg")
endforeach()
list(REMOVE_DUPLICATES native_icon_sources)

set(native_icon_dir "${CMAKE_CURRENT_BINARY_DIR}/native-icons")
set(native_icon_manifest "${CMAKE_CURRENT_BINARY_DIR}/native-icon-sources.txt")
list(JOIN native_icon_sources "\n" native_icon_source_lines)
file(GENERATE OUTPUT "${native_icon_manifest}" CONTENT "${native_icon_source_lines}\n")
set(native_icon_files)
foreach(icon_source IN LISTS native_icon_sources)
    get_filename_component(icon_name "${icon_source}" NAME)
    list(APPEND native_icon_files "${native_icon_dir}/${icon_name}")
endforeach()
add_custom_command(OUTPUT ${native_icon_files}
    COMMAND "${WORKSPACE_NATIVE_PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/prepare-native-icons.py"
        "${native_icon_dir}" "${native_icon_manifest}"
    DEPENDS scripts/prepare-native-icons.py "${native_icon_manifest}" ${native_icon_sources}
    VERBATIM)
qt_add_resources(workspace-native-ui native_icons PREFIX /workspace/icons
    BASE "${native_icon_dir}" FILES ${native_icon_files})
# Issue #1082: white mask copies of the sidebar notification glyphs. Qt's
# MultiEffect colorization multiplies into the source raster, and the vendored
# glyphs paint via currentColor (black through Qt's SVG renderer), so the tinted
# meta-row slots consume these masks through the same build-time pipeline and
# the multiply resolves to the token color. Kept in its own prefix so
# /workspace/icons stays the byte-parity mirror of the reference assets.
# Issue #1194: the remaining Main.qml colorizationColor slots consume these
# masks too (notice glyphs, folder chip, stream pin, selection check).
# Issue #1196: the calls header, channel-info call button and the inbox and
# profile glyph components consume the same white-mask pipeline; every asset
# that can flow into those four colorizationColor slots is listed here (all
# verified to carry currentColor in the vendored source).
set(native_tint_mask_icons bell_off topic_follow at info chat_bubble pin check
    folders profile channels folder_open folder phone close account_circle
    alternate_email business_center handshake group globe_location_pin mail
    schedule calendar_month celebration stylus copy images delete home
    border_color links
    # #1327 mail compose format toolbar menu triggers
    # (docs/NATIVE_DESKTOP_MAIL_COMPOSE_EDITOR.md): caret + glyph tinted via
    # MultiEffect, so they render through the white-mask pipeline.
    composer-arrow-drop-down composer-format-color
    composer-format-size composer-format-align-center
    # #1252 mail compose dock pill glyphs (docs/NATIVE_DESKTOP_MAIL_COMPOSE_CHROME.md).
    drafts chevron-up
    # #1195 media viewer + incoming-call glyph slots (#1123 tint sweep).
    pause play_arrow volume_off volume_up download chevron-right videos
    # #1197 channel-topics bell, services tiles, diagnostics log glyphs,
    # chat-background panel and the licenses close button (#1123 tint sweep);
    # all verified to carry currentColor in the vendored source.
    bell files grid plus
    # #1397 residual mail tint sites (#1123 integration audit): connect-dialog
    # disclosure chevron, reader respond glyphs and the outbox warning row.
    chevron-down reply forward warning
    # #1482 chat-bubble starred marker + hover toggle (docs/
    # NATIVE_DESKTOP_MESSAGE_STAR_MARKER.md): both glyphs feed a
    # colorizationColor slot, so they consume the white-mask side.
    selected_bookmark_icon marker_outline)
set(native_tint_mask_sources)
foreach(icon IN LISTS native_tint_mask_icons)
    list(APPEND native_tint_mask_sources "${CMAKE_CURRENT_SOURCE_DIR}/../web/src/shared/assets/icons/${icon}.svg")
endforeach()
set(native_tint_mask_dir "${CMAKE_CURRENT_BINARY_DIR}/native-icons-tinted")
set(native_tint_mask_manifest "${CMAKE_CURRENT_BINARY_DIR}/native-tint-mask-sources.txt")
list(JOIN native_tint_mask_sources "\n" native_tint_mask_source_lines)
file(GENERATE OUTPUT "${native_tint_mask_manifest}" CONTENT "${native_tint_mask_source_lines}\n")
set(native_tint_mask_files)
foreach(icon_source IN LISTS native_tint_mask_sources)
    get_filename_component(icon_name "${icon_source}" NAME)
    list(APPEND native_tint_mask_files "${native_tint_mask_dir}/${icon_name}")
endforeach()
add_custom_command(OUTPUT ${native_tint_mask_files}
    COMMAND "${WORKSPACE_NATIVE_PYTHON3}" "${CMAKE_CURRENT_SOURCE_DIR}/scripts/prepare-native-icons.py"
        --tint-mask "${native_tint_mask_dir}" "${native_tint_mask_manifest}"
    DEPENDS scripts/prepare-native-icons.py "${native_tint_mask_manifest}" ${native_tint_mask_sources}
    VERBATIM)
qt_add_resources(workspace-native-ui native_icons_tinted PREFIX /workspace/icons-masked
    BASE "${native_tint_mask_dir}" FILES ${native_tint_mask_files})
qt_add_resources(workspace-native-ui native_brand PREFIX /workspace/brand
    BASE ../web/public FILES ../web/public/organization-fallback.svg ../web/public/favicon.svg)
# Chat background presets (issue #637): the reference feature's own SVG assets
# (features/chat-background/assets, aspect 8/5) bundled verbatim.
qt_add_resources(workspace-native-ui native_chat_background PREFIX /workspace/chat-background
    BASE ../web/src/features/chat-background/assets FILES
    ../web/src/features/chat-background/assets/mountains.svg
    ../web/src/features/chat-background/assets/sea.svg
    ../web/src/features/chat-background/assets/forest.svg)
qt_add_resources(workspace-native-ui native_app_icon PREFIX /workspace/brand
    BASE ../electron/resources FILES ../electron/resources/icon.png)

qt_add_executable(workspace-native WIN32 MACOSX_BUNDLE src/main.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(workspace-native PRIVATE src/live-acceptance-trace.cpp)
endif()
target_compile_definitions(workspace-native PRIVATE WORKSPACE_NATIVE_VERSION="${PROJECT_VERSION}")
# Optional compiled-in default-organization shortcut for the login wizard
# (docs/NATIVE_DESKTOP_LOGIN.md). Empty keeps the block hidden, matching the
# reference gate on DEFAULT_LOGIN_ORGANIZATION_URL.
set(WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_URL "" CACHE STRING
    "Default login organization origin compiled into the binary")
set(WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_NAME "" CACHE STRING
    "Display name for the default login organization shortcut")
foreach(default_login_org IN ITEMS URL NAME)
    if(NOT WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_${default_login_org} STREQUAL "")
        set_property(SOURCE src/native-controller.cpp APPEND PROPERTY COMPILE_DEFINITIONS
            WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_${default_login_org}="${WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_${default_login_org}}")
    endif()
endforeach()
# #1442: mail provider presets compiled into the binary
# (docs/NATIVE_DESKTOP_MAIL_PROVIDER_PRESETS.md, the reference
# VITE_MAIL_PRESETS build-time channel). Empty keeps the dialog custom-only.
set(WORKSPACE_NATIVE_MAIL_PRESETS "" CACHE STRING
    "JSON array of mail provider presets compiled into the binary (reference VITE_MAIL_PRESETS analogue)")
# The JSON embeds through a generated header with a raw string literal: a
# quoted compile definition cannot survive the JSON's own double quotes
# (exo-review finding 4859049313), and the generator is unit-covered by
# tests/mail-presets-channel-test.py including the non-empty configuration.
set(WORKSPACE_NATIVE_MAIL_PRESETS_TEMPLATE "${CMAKE_CURRENT_SOURCE_DIR}/resources/mail-presets-json.h.in")
set(WORKSPACE_NATIVE_MAIL_PRESETS_OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/gen/native_mail_presets_json.h")
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/MailPresets.cmake")
target_link_libraries(workspace-native PRIVATE workspace-native-ui workspace-native-desktop OpenSSL::SSL)
if(WIN32)
    target_link_libraries(workspace-native PRIVATE shell32)
endif()
if(APPLE)
    # QML loads the SVG image reader at runtime. macdeployqt discovers that
    # plugin from the app's QtSvg framework dependency.
    target_link_libraries(workspace-native PRIVATE "$<LINK_LIBRARY:NEEDED_FRAMEWORK,Qt6::Svg>")
endif()
qt_add_qml_module(workspace-native
    URI Exordos.Workspace.Native
    RESOURCE_PREFIX /workspace/qml
    NO_RESOURCE_TARGET_PATH
    NO_GENERATE_QMLTYPES
    QML_FILES ${native_qml_files})
set_target_properties(workspace-native PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos-info.plist.in"
    MACOSX_BUNDLE_BUNDLE_NAME "Workspace Native"
    MACOSX_BUNDLE_GUI_IDENTIFIER "com.exordos.workspace.native.preview"
    MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}")

if(WIN32)
    enable_language(RC)
    set(WORKSPACE_NATIVE_WINDOWS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../electron/resources/icon.ico")
    configure_file(resources/workspace-native.rc.in workspace-native.rc @ONLY)
    target_sources(workspace-native PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/workspace-native.rc")
elseif(APPLE)
    set(native_macos_icon "${CMAKE_CURRENT_SOURCE_DIR}/../electron/resources/icon.icns")
    target_sources(workspace-native PRIVATE "${native_macos_icon}")
    set_source_files_properties("${native_macos_icon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(workspace-native PROPERTIES MACOSX_BUNDLE_ICON_FILE icon.icns)
endif()

foreach(target workspace-native-core workspace-native-ui workspace-native-desktop workspace-native)
    if(MSVC)
        # ARM64 controller and Qt-generated QML sources exceed standard COFF section counts.
        target_compile_options(${target} PRIVATE /W4 /utf-8 /bigobj)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endforeach()

install(TARGETS workspace-native BUNDLE DESTINATION . RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
if(MSVC)
    include(InstallRequiredSystemLibraries)
endif()
install(FILES ../../LICENSE resources/unicode_emoji.LICENSE resources/emoji_picker.LICENSE resources/md4c.LICENSE resources/openssl.LICENSE resources/montserrat.LICENSE
    DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/workspace-native-preview)
if(UNIX AND NOT APPLE)
    install(IMPORTED_RUNTIME_ARTIFACTS md4c::md4c md4c::md4c-html
        LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
    # HEVC decoder for HEIC previews (#638): dlopen'd by libheif at runtime,
    # so it is outside the executable's ELF closure and Qt deployment misses it.
    if(WORKSPACE_NATIVE_HEIF_PLUGIN_LIBRARY)
        install(FILES "${WORKSPACE_NATIVE_HEIF_PLUGIN_LIBRARY}"
            DESTINATION ${CMAKE_INSTALL_LIBDIR}/heif-plugins)
        install(FILES ${WORKSPACE_NATIVE_DE265_LIBRARIES}
            DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endif()
    # Keep the HPKE provider and Qt's TLS backend on the same OpenSSL runtime.
    # FindOpenSSL exposes UNKNOWN imported targets, so install the actual files
    # rather than a developer .so symlink or IMPORTED_RUNTIME_ARTIFACTS.
    foreach(crypto_target OpenSSL::Crypto OpenSSL::SSL)
        get_target_property(crypto_library ${crypto_target} IMPORTED_LOCATION)
        file(REAL_PATH "${crypto_library}" crypto_runtime_library)
        install(FILES "${crypto_runtime_library}" DESTINATION ${CMAKE_INSTALL_LIBDIR})
    endforeach()
    # Call WebEngine runtime (#728): the call view loads lazily through a
    # Loader, so the QML import scanner never sees QtWebEngine/QtWebChannel
    # and the deploy scripts ship none of it. The runtime is therefore a
    # required configure input (the libheif plugins' rule): a missing
    # qt6-webengine-dev, QtWebEngineProcess or resource pack fails at
    # configure, not in the shipped package.
    find_package(Qt6 REQUIRED COMPONENTS WebEngineQuick)
    get_target_property(WORKSPACE_NATIVE_QT_QMAKE Qt6::qmake IMPORTED_LOCATION)
    foreach(query QML LIBS DATA LIBEXECS)
        execute_process(COMMAND "${WORKSPACE_NATIVE_QT_QMAKE}" -query QT_INSTALL_${query}
            OUTPUT_VARIABLE "WORKSPACE_NATIVE_QT_${query}_DIR" OUTPUT_STRIP_TRAILING_WHITESPACE)
    endforeach()
    set(WORKSPACE_NATIVE_WEBENGINE_PROCESS "${WORKSPACE_NATIVE_QT_LIBEXECS_DIR}/QtWebEngineProcess")
    if(NOT EXISTS "${WORKSPACE_NATIVE_WEBENGINE_PROCESS}")
        message(FATAL_ERROR "QtWebEngineProcess not found at ${WORKSPACE_NATIVE_WEBENGINE_PROCESS} "
            "(the call runtime needs libqt6webenginecore6-bin)")
    endif()
    if(NOT EXISTS "${WORKSPACE_NATIVE_QT_DATA_DIR}/resources/qtwebengine_resources.pak")
        message(FATAL_ERROR "qtwebengine_resources.pak not found under ${WORKSPACE_NATIVE_QT_DATA_DIR}/resources "
            "(the call runtime needs libqt6webengine6-data)")
    endif()
    # The V8 startup snapshot lives next to the .pak trees and is resolved from
    # the packaged resources directory at renderer startup; without it the
    # helper aborts with "Error loading V8 startup snapshot file" (#804).
    if(NOT EXISTS "${WORKSPACE_NATIVE_QT_DATA_DIR}/resources/v8_context_snapshot.bin")
        message(FATAL_ERROR "v8_context_snapshot.bin not found under ${WORKSPACE_NATIVE_QT_DATA_DIR}/resources "
            "(the call renderer aborts without the V8 startup snapshot, #804)")
    endif()
    install(FILES resources/workspace-native.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
        RENAME com.exordos.workspace.native.preview.desktop)
    install(FILES ../electron/resources/icon.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/512x512/apps
        RENAME com.exordos.workspace.native.preview.png)
endif()
set(native_deploy_plugin_args)
if(UNIX AND NOT APPLE)
    # Qt's default Linux deployment can select only XCB, even on a Wayland
    # desktop. Include the Wayland platform and its dynamically loaded helpers.
    list(APPEND native_deploy_plugin_args
        NO_TRANSLATIONS
        INCLUDE_PLUGINS qwayland qsvg qsvgicon qgif qwebp
        INCLUDE_PLUGIN_TYPES wayland-shell-integration
            wayland-graphics-integration-client wayland-decoration-client)
endif()
qt_generate_deploy_qml_app_script(TARGET workspace-native
    OUTPUT_SCRIPT deploy_script MACOS_BUNDLE_POST_BUILD ${native_deploy_plugin_args})
install(SCRIPT ${deploy_script})
if(UNIX AND NOT APPLE)
    # Debian/Ubuntu Qt6WebEngine builds against the system ICU and ships no
    # icudtl.dat under /usr/share/qt6/resources, so Qt's WebEngineCore deploy
    # hook (an unguarded file(INSTALL) over its hardcoded data-file list)
    # aborts every staged install on Ubuntu runners. InstallWebEngineRuntime
    # (below) stages all WebEngine assets itself - process, paks, locales,
    # libraries - so the system hook only duplicates work AND breaks the
    # install; neutralize it. The generated deploy script includes this
    # per-target file right after QtDeploySupport.cmake and before the deploy
    # call (OPTIONAL slot, unpopulated in Qt 6.10.2); function definitions are
    # resolved at hook-call time, so this redefinition wins.
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/.qt/workspace-native-plugins.cmake"
"# Generated by packages/native/CMakeLists.txt - see the comment there.
function(_qt_internal_webenginecore_deploy_hook)
endfunction()
")
    # WebEngine assets must land after the deploy script (it generates the
    # qt.conf whose QmlImports entry this script follows) and before
    # FinalizeLinuxRuntime (it sets $ORIGIN rpaths on the copied libraries).
    configure_file(cmake/InstallWebEngineRuntime.cmake.in InstallWebEngineRuntime.cmake @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/InstallWebEngineRuntime.cmake")
    # The app currently supports English/source strings and Russian. Deploy
    # only the reviewed Qt locale instead of every unrelated SDK catalog.
    qt_generate_deploy_script(TARGET workspace-native OUTPUT_SCRIPT native_translations_script
        CONTENT "qt_deploy_translations(LOCALES ru)")
    install(SCRIPT ${native_translations_script})
    configure_file(cmake/FinalizeLinuxRuntime.cmake.in FinalizeLinuxRuntime.cmake @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/FinalizeLinuxRuntime.cmake")
endif()

if(BUILD_TESTING)
    option(WORKSPACE_NATIVE_QUICK_GATE "Use independent QtTest processes for headless Linux CI" OFF)
    if(WORKSPACE_NATIVE_QUICK_GATE)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
    endif()
    find_package(Qt6 REQUIRED COMPONENTS Test DBus)
    add_executable(native-updater-test tests/native-updater-test.cpp src/native-updater.cpp src/native-updater.h
        src/native-updater-taskbar.cpp src/native-updater-taskbar.h)
    target_include_directories(native-updater-test PRIVATE src)
    target_link_libraries(native-updater-test PRIVATE Qt6::Core Qt6::Gui Qt6::Network Qt6::Test Qt6::DBus)
    if(TARGET workspace-native-platform-shell)
        target_link_libraries(native-updater-test PRIVATE workspace-native-platform-shell)
    endif()
    add_test(NAME native-updater COMMAND native-updater-test)
    set_tests_properties(native-updater PROPERTIES TIMEOUT 180)
    # Focused selection of the LauncherEntry bus case (its own entry so
    # `ctest -R native-updater` gates it explicitly); it also runs inside the
    # full native-updater binary run, which is what the CI '^native-updater$'
    # step selects.
    add_test(NAME native-updater-launcher-entry COMMAND native-updater-test
        downloadProgressReachesTheLauncherEntryChannel)
    set_tests_properties(native-updater-launcher-entry PROPERTIES TIMEOUT 180)

    add_executable(native-support-report-test tests/native-support-report-test.cpp)
    target_link_libraries(native-support-report-test PRIVATE workspace-native-support Qt6::Test)
    add_test(NAME native-support-report COMMAND native-support-report-test)
    set_tests_properties(native-support-report PROPERTIES LABELS unit TIMEOUT 30)

    # Real About leaf policy with public QObject adapters; no network/window.
    add_executable(native-about-policy-test tests/native-about-policy-test.cpp)
    target_link_libraries(native-about-policy-test PRIVATE workspace-native-ui Qt6::Test)
    qt_add_resources(native-about-policy-test native_about_policy_qml
        PREFIX /workspace/qml BASE qml FILES
            qml/NativeAboutDrawer.qml qml/NativeIconButton.qml qml/NativeTheme.qml
            qml/NativeUpdateInstalledToast.qml)
    add_test(NAME native-about-policy COMMAND native-about-policy-test)
    set_tests_properties(native-about-policy PROPERTIES TIMEOUT 30)

    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(file-publication-race SHARED tests/file-publication-race.cpp)
        target_link_libraries(file-publication-race PRIVATE ${CMAKE_DL_LIBS})
    endif()
    find_program(WORKSPACE_NATIVE_LUPDATE NAMES lupdate-qt6 lupdate6 lupdate
        HINTS "${native_qt_tools}" /usr/lib/qt6/bin REQUIRED)
    foreach(test api-client domain workspace-reference file-client avatar-images message-images native-design native-heif native-markdown native-chat-crypto native-chat-key-vault native-chat-runtime native-chat-background native-preferences native-hotkeys native-auth-guard native-locale native-instance native-cache native-cache-service native-cache-preferences native-draft-store native-draft-service native-drafts native-draft-sync session session-vault realtime-client native-window native-desktop native-call native-mail)
        add_executable(${test}-test tests/${test}-test.cpp)
        target_link_libraries(${test}-test PRIVATE workspace-native-ui Qt6::Test Qt6::DBus)
        if(test STREQUAL "file-client" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
            add_dependencies(file-client-test file-publication-race)
            target_compile_definitions(file-client-test PRIVATE
                WORKSPACE_PUBLICATION_RACE_LIBRARY="$<TARGET_FILE:file-publication-race>")
        endif()
        if(test STREQUAL "native-desktop")
            target_link_libraries(${test}-test PRIVATE workspace-native-desktop)
        endif()
        if(test STREQUAL "native-locale")
            target_compile_definitions(${test}-test PRIVATE
                WORKSPACE_NATIVE_LUPDATE_EXECUTABLE="${WORKSPACE_NATIVE_LUPDATE}"
                WORKSPACE_NATIVE_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        endif()
        if(test STREQUAL "native-chat-crypto")
            target_compile_definitions(${test}-test PRIVATE
                WORKSPACE_NATIVE_CRYPTO_VECTORS="${CMAKE_CURRENT_SOURCE_DIR}/tests/workspace-chat-crypto-v1-vectors.json")
        endif()
        if(test STREQUAL "native-call")
            # #250/#251/#252 source-contract guards read the shipped embed
            # sources from the source tree (the same files qrc embeds).
            target_compile_definitions(${test}-test PRIVATE
                WORKSPACE_NATIVE_CALL_QML_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml")
        endif()
        if(test STREQUAL "native-mail")
            # #879: the mailbox slice instantiates NativeMailPage.qml from the
            # source tree; the Main.qml wiring lands with the window cases.
            target_compile_definitions(${test}-test PRIVATE
                WORKSPACE_NATIVE_MAIL_QML_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/qml")
        endif()
        # Only the window harness loads the scene; the production executable embeds
        # the same sources as a QML module so deployment scans its actual imports.
        if(test STREQUAL "native-window")
            target_link_libraries(${test}-test PRIVATE Qt6::Widgets)
            if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
                # #1430: the terminate guard prints backtraces via dladdr; the
                # executable must export its symbols for those frames to be
                # named instead of bare offsets in Release builds.
                target_link_options(${test}-test PRIVATE -Wl,--export-dynamic)
            endif()
            target_compile_definitions(${test}-test PRIVATE
                EXPECTED_LOGIN_ORG_URL="${WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_URL}"
                EXPECTED_LOGIN_ORG_NAME="${WORKSPACE_NATIVE_DEFAULT_LOGIN_ORGANIZATION_NAME}")
            qt_add_resources(${test}-test native_qml
                PREFIX /workspace/qml BASE qml FILES ${native_qml_files})
        endif()
        set_target_properties(${test}-test PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
        if(test STREQUAL "native-window")
            # Issue #657: the window suite is registered below as measured
            # timing buckets, not as one 28-minute ctest entry. The binary
            # itself is still built and linked here.
        else()
            add_test(NAME native-${test} COMMAND ${test}-test)
            set_tests_properties(native-${test} PROPERTIES TIMEOUT 45)
        endif()
        if(test STREQUAL "native-mail")
            # #1327: the format-toolbar cases grew the group to 44-45 s solo,
            # and the composed merge-group tree timed out at 45.01 s with no
            # case failed at the kill point (group run 47589390179). Raise the
            # ceiling like the window/e2ee precedents (#103: never tune a
            # ceiling to single-digit margins of one host's runtime); QtTest
            # keeps enforcing its per-case deadlines inside the group.
            # #1474: the connect-dialog preset witnesses (provider quick
            # select + the hostless serverHost flow) measure a 109 s worst
            # case on the gate host (a run carrying failing co-runners);
            # raise 120 -> 180 to keep more than a single-digit margin.
            # #1473: the row-control cases grew the group to 85.5-86.5 s solo
            # (250 passed, 0 failed, 84.4-85.4 s QtTest totals) while the
            # composed merge-group tree passed at 115.5 s against the 120 s
            # ceiling and then timed out at 120.02 s with no case failed at
            # the kill point (runs 48615125098/48638991011). 180 s = worst
            # measured runtime plus suite-load headroom (#16/#103).
            set_tests_properties(native-${test} PROPERTIES TIMEOUT 180)
        elseif(test STREQUAL "native-cache")
            # Whole-group runtime on the GPU-less reference stand measures 82.9-94.2s
            # across solo runs, and the suite-context run was killed at the old 90s
            # ceiling after printing PASS for the whole list. 150s = worst measured
            # runtime plus suite-load headroom (issues #16/#17/#18/#22: never tune a
            # ceiling to single-digit margins of one host's runtime).
            set_tests_properties(native-${test} PROPERTIES TIMEOUT 150)
        elseif(test STREQUAL "native-window")
            # Include the direct-chat keyboard, recovery and rendering cases.
            # Whole-group runtime measures 365.8s solo on the GPU-less host
            # (373 cases, 0 failed, issue #197 gate), already above the old
            # 360s ceiling that made the group a deterministic timeout. The
            # poll-bubble (#216) and reply-selection (#218) cases took the solo
            # runtime to 487.3s at tip against the old 480s ceiling (issue
            # #283); this host measured 463/463 passed in 503.4s solo.
            # Startup picker, profile-drawer, media-viewer, quote and
            # quick-reaction window cases (0.25.x) then took the solo runtime
            # to 644.4s (525 cases) against the 600s ceiling - the group timed
            # out with no case failed at the kill point (issue #331). 750s =
            # worst measured runtime plus suite-load headroom (#16/#103: never
            # tune a ceiling to single-digit margins of one host's runtime).
            # Issue #1 adds 56 visible opening/position rows (~154s). The
            # enlarged group reached 900s before completing the late profile
            # cases. Retain every assertion and allow the complete group to run.
            # The fullscreen/F11 window cases added in 0.36.0 took the complete
            # group to 1231.3s solo (896 passed, 2 skipped, zero failed) which
            # is past the 1200s ceiling: the group timed out deterministically
            # with no case failed at the kill point, under -j6 and on an empty
            # machine alike. The longest inter-case gap stayed at 12s, so this
            # is accumulated group size, not one slow case.
            # The hosted desktop took 1455s. A Release VM took 1491s for
            # 1132 rows and a loaded local host reached only 655 rows in 1500s.
            # QtTest keeps enforcing its per-case deadlines inside this group.
            # Issue #657: the group is no longer a single ctest entry, so no
            # group-wide TIMEOUT is set here; the measured buckets below carry
            # their own ceilings.
        elseif(test STREQUAL "native-drafts")
            # Full record/byte/metadata pressure plus retained-operation cases.
            set_tests_properties(native-${test} PROPERTIES TIMEOUT 90)
        elseif(test STREQUAL "native-draft-sync")
            set_tests_properties(native-${test} PROPERTIES TIMEOUT 120)
        endif()
    endforeach()
    # Loopback coverage for the text submission protocol used by MailStore.
    add_executable(mail-text-submission-test
        tests/mail-text-submission-test.cpp)
    target_link_libraries(mail-text-submission-test PRIVATE workspace-native-core Qt6::Test)
    add_test(NAME native-mail-text-submission COMMAND mail-text-submission-test)
    set_tests_properties(native-mail-text-submission PROPERTIES TIMEOUT 20)
    # The markdown renderer has a 20 ms wall-clock guard for quadratic entity decoding.
    set_tests_properties(native-native-markdown PROPERTIES RUN_SERIAL TRUE)
    add_test(NAME native-hotkeys-ui COMMAND native-window-test shortcutSettingsSearchRecordingAndHelp)
    add_test(NAME native-native-draft-workload COMMAND native-window-test)
    set_tests_properties(native-native-draft-workload PROPERTIES TIMEOUT 180
        ENVIRONMENT "CASSI_NATIVE_DRAFT_WORKLOAD=1;CASSI_NATIVE_DRAFT_WORKLOAD_REPORT=${CMAKE_CURRENT_BINARY_DIR}/Testing/native-draft-workload.json;WORKSPACE_NATIVE_TOPIC_PRELOAD=0")
    # Issue #657: native-native-window ran 1716 s in CI as a single ctest entry,
    # dictating the wall clock of every full-gate shard. Register it instead as
    # hash-stable buckets generated from committed per-case timing fragments
    # (scripts/gen-test-buckets.py, issue #675): bucket = crc32(name) mod N, so
    # adding a case edits only its own lines and lane rebases stay mergeable.
    # Each bucket targets under 120 s of CI time; functions measured over the
    # ceiling run as their own entries (BUCKETS_OVER). The stride shard slices
    # spread the parts across shards. The headless sync guard recomputes the
    # layout from the fragments and fails whenever a QtTest case is added
    # without recording its timing fragment.
    include(${CMAKE_CURRENT_LIST_DIR}/tests/window-test-buckets.cmake)
    foreach(window_bucket RANGE 1 ${WORKSPACE_NATIVE_WINDOW_BUCKETS_COUNT})
        add_test(NAME native-native-window-part${window_bucket}
            COMMAND native-window-test ${WORKSPACE_NATIVE_WINDOW_BUCKET_${window_bucket}})
        set_tests_properties(native-native-window-part${window_bucket} PROPERTIES
            TIMEOUT 600 LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "WORKSPACE_NATIVE_TOPIC_PRELOAD=0")
    endforeach()
    foreach(window_heavy IN LISTS WORKSPACE_NATIVE_WINDOW_BUCKETS_OVER)
        add_test(NAME native-native-window-heavy-${window_heavy}
            COMMAND native-window-test ${window_heavy})
        set_tests_properties(native-native-window-heavy-${window_heavy} PROPERTIES
            TIMEOUT 600 LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "WORKSPACE_NATIVE_TOPIC_PRELOAD=0")
    endforeach()
    find_program(WORKSPACE_NATIVE_PYTHON3_EXECUTABLE NAMES python3 REQUIRED)
    add_test(NAME native-window-buckets-sync
        COMMAND ${WORKSPACE_NATIVE_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_LIST_DIR}/tests/window-buckets-sync.py
            $<TARGET_FILE:native-window-test>
            ${CMAKE_CURRENT_LIST_DIR}/tests/window-test-buckets.cmake)
    set_tests_properties(native-window-buckets-sync PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    # Test-only real TLS/source-JS grant workflow; no runtime/download dependency.
    find_program(WORKSPACE_NATIVE_E2EE_NODE_EXECUTABLE node REQUIRED)
    find_program(WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE openssl REQUIRED)
    target_compile_definitions(native-window-test PRIVATE
        WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE="${WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE}")
    # All controller suites share one mock-server fixture and certificate lifecycle.
    add_library(native-controller-test-support STATIC
        tests/support/native-test-harness.h tests/support/controller-notifications-fixtures.h)
    target_link_libraries(native-controller-test-support PUBLIC workspace-native-ui workspace-native-desktop
        Qt6::Test Qt6::DBus Qt6::Widgets)
    target_compile_definitions(native-controller-test-support PUBLIC
        WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE="${WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE}")
    add_executable(native-window-warm-restore-test tests/native-window-warm-restore-test.cpp)
    target_link_libraries(native-window-warm-restore-test PRIVATE native-controller-test-support)
    qt_add_resources(native-window-warm-restore-test native_qml
        PREFIX /workspace/qml BASE qml FILES ${native_qml_files})
    add_test(NAME native-native-window-warm-restore COMMAND native-window-warm-restore-test)
    set_tests_properties(native-native-window-warm-restore PROPERTIES TIMEOUT 60 LABELS "gui" RESOURCE_LOCK "xdisplay")
    add_executable(native-window-chat-motion-test tests/native-window-chat-motion-test.cpp)
    target_link_libraries(native-window-chat-motion-test PRIVATE native-controller-test-support)
    qt_add_resources(native-window-chat-motion-test native_qml
        PREFIX /workspace/qml BASE qml FILES ${native_qml_files})
    add_test(NAME native-window-chat-motion COMMAND native-window-chat-motion-test)
    set_tests_properties(native-window-chat-motion PROPERTIES TIMEOUT 120 LABELS "gui" RESOURCE_LOCK "xdisplay")
    set(native_controller_suites
        activity calls channels diagnostics direct-chat encrypted-channels ext-provider feed forward history inbox keys media mentions
        navigation notifications outbox polls profiles reactions replies sessions sidebar topics transfers)
    foreach(area IN LISTS native_controller_suites)
        set(target "native-controller-${area}-test")
        add_executable(${target} "tests/${target}.cpp")
        target_link_libraries(${target} PRIVATE native-controller-test-support)
        set_target_properties(${target} PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
        if(area MATCHES "^(history|channels)$")
            # Issue #1342: the two slowest headless suites register as balanced
            # ctest buckets generated from solo per-case QtTest timings
            # (scripts/gen-test-buckets.py), so no single controller entry runs
            # over 120 s on any gate. Same crc32 membership rule and headless
            # drift guard as the window (#675) and e2ee-read suites.
            string(TOUPPER ${area} controller_area_upper)
            include(${CMAKE_CURRENT_LIST_DIR}/tests/controller-${area}-test-buckets.cmake)
            foreach(controller_bucket RANGE 1 ${WORKSPACE_NATIVE_CONTROLLER_${controller_area_upper}_BUCKETS_COUNT})
                add_test(NAME native-controller-${area}-part${controller_bucket}
                    COMMAND ${target} ${WORKSPACE_NATIVE_CONTROLLER_${controller_area_upper}_BUCKET_${controller_bucket}})
                set_tests_properties(native-controller-${area}-part${controller_bucket} PROPERTIES
                    LABELS controller TIMEOUT 300 COST 100)
            endforeach()
            add_test(NAME native-controller-${area}-buckets-sync
                COMMAND ${WORKSPACE_NATIVE_PYTHON3_EXECUTABLE}
                    ${CMAKE_CURRENT_LIST_DIR}/tests/qt-test-buckets-sync.py
                    $<TARGET_FILE:${target}>
                    ${CMAKE_CURRENT_LIST_DIR}/tests/controller-${area}-test-buckets.cmake
                    --prefix WORKSPACE_NATIVE_CONTROLLER_${controller_area_upper}
                    --fragments ${CMAKE_CURRENT_LIST_DIR}/tests/bucket-timings/controller-${area})
            # The guarded binary is only built by the controller test job, so
            # the guard must carry the controller label: the auto headless
            # label alone lands it in "Headless other tests", where the
            # controller binaries are not built (FileNotFoundError on -functions).
            set_tests_properties(native-controller-${area}-buckets-sync PROPERTIES TIMEOUT 30
                LABELS controller
                ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
        else()
            add_test(NAME "native-controller-${area}" COMMAND ${target})
            set_tests_properties("native-controller-${area}" PROPERTIES LABELS controller TIMEOUT 300)
        endif()
    endforeach()
    if(WORKSPACE_NATIVE_QUICK_GATE)
        # Start the measured longest headless suites early on fresh CI runners.
        # (history/channels now run as bucketed parts carrying COST 100 each.)
        set_tests_properties(native-controller-profiles native-controller-replies native-controller-direct-chat PROPERTIES COST 90)
        set_tests_properties(native-controller-sidebar native-controller-navigation native-controller-encrypted-channels PROPERTIES COST 75)
        set_tests_properties(native-controller-sessions PROPERTIES COST 50)
        set_tests_properties(native-controller-outbox native-controller-topics native-controller-transfers
            native-controller-notifications native-native-drafts native-realtime-client PROPERTIES COST 40)
    endif()
    # These suites share the real desktop clipboard or window focus on the full gate.
    set_tests_properties(native-controller-media native-controller-navigation
        native-controller-notifications native-controller-transfers PROPERTIES RESOURCE_LOCK xdisplay)
    target_compile_definitions(native-controller-encrypted-channels-test PRIVATE
        WORKSPACE_NATIVE_MAIN_QML_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/qml/Main.qml")
    target_compile_definitions(native-controller-ext-provider-test PRIVATE
        WORKSPACE_NATIVE_EXT_PROVIDER_DIALOG_QML="${CMAKE_CURRENT_SOURCE_DIR}/qml/NativeExternalProviderDialog.qml")
    target_compile_definitions(native-controller-diagnostics-test PRIVATE
        WORKSPACE_NATIVE_DIAGNOSTICS_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/src/native-logging.cpp")
    # Actual local TLS/h2 transport regressions. Existing QtTest failOnWarning policy is untouched.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_library(native-clipboard-slow-read SHARED tests/clipboard-slow-read.cpp)
        target_link_libraries(native-clipboard-slow-read PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME native-clipboard-lifecycle COMMAND native-controller-transfers-test destroyingControllerCancelsClipboardSnapshotPreparation)
        set_tests_properties(native-clipboard-lifecycle PROPERTIES TIMEOUT 20
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;CASSI_SLOW_CLIPBOARD_TEST=1;LD_PRELOAD=$<TARGET_FILE:native-clipboard-slow-read>")
        add_test(NAME native-clipboard-slow-ui COMMAND native-window-test confirmedSlowClipboardCopyRemainsVisibleAndCancellable)
        set_tests_properties(native-clipboard-slow-ui PROPERTIES TIMEOUT 30 LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_SLOW_CLIPBOARD_TEST=1;LD_PRELOAD=$<TARGET_FILE:native-clipboard-slow-read>")
        add_test(NAME native-clipboard-consent COMMAND native-controller-transfers-test clipboardDoesNotReadBeforeConfirmation)
        set_tests_properties(native-clipboard-consent PROPERTIES TIMEOUT 20
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;CASSI_PRECONFIRM_TEST=1;LD_PRELOAD=$<TARGET_FILE:native-clipboard-slow-read>")
        add_library(native-clipboard-path-race SHARED tests/clipboard-path-race.cpp)
        target_link_libraries(native-clipboard-path-race PRIVATE ${CMAKE_DL_LIBS})
        add_test(NAME native-clipboard-path-race COMMAND native-controller-transfers-test clipboardPathResolutionRaceCannotUploadAnotherFile)
        set_tests_properties(native-clipboard-path-race PROPERTIES TIMEOUT 20
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen;CASSI_CLIPBOARD_PATH_RACE=1;LD_PRELOAD=$<TARGET_FILE:native-clipboard-path-race>")
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME native-clipboard-gui-gate COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/clipboard-gui-gate.py" "${CMAKE_CURRENT_BINARY_DIR}")
        add_executable(native-updater-http2-recovery-driver tests/updater-http2/recovery.cpp src/native-updater.cpp src/native-updater.h)
        target_include_directories(native-updater-http2-recovery-driver PRIVATE src)
        target_link_libraries(native-updater-http2-recovery-driver PRIVATE Qt6::Core Qt6::Network OpenSSL::SSL)
        add_executable(native-updater-http2-controls-driver tests/updater-http2/controls.cpp src/native-updater.cpp src/native-updater.h)
        target_include_directories(native-updater-http2-controls-driver PRIVATE src)
        target_link_libraries(native-updater-http2-controls-driver PRIVATE Qt6::Core Qt6::Network OpenSSL::SSL)
        foreach(case recovery two-fail reset-cap http-403 http-404 http-429 http-503 schema postheaders tls http1 cancel destroy replacement deadline ipv6 archive-policy endpoint-admission)
            add_test(NAME "native-updater-http2-${case}" COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tests/updater-http2/run.py"
                --case "${case}" --driver "$<TARGET_FILE:native-updater-http2-controls-driver>"
                --recovery-driver "$<TARGET_FILE:native-updater-http2-recovery-driver>"
                --updater-source-dir "${CMAKE_CURRENT_SOURCE_DIR}/src"
                --node "${WORKSPACE_NATIVE_E2EE_NODE_EXECUTABLE}" --openssl "${WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE}"
                --output-root "${CMAKE_CURRENT_BINARY_DIR}/Testing/updater-h2")
            set_tests_properties("native-updater-http2-${case}" PROPERTIES TIMEOUT 180 LABELS "updater;transport;tls;http2")
        endforeach()
    endif()
    add_executable(native-e2ee-read-test tests/native-e2ee-read-test.cpp)
    target_link_libraries(native-e2ee-read-test PRIVATE workspace-native-core Qt6::Test)
    target_compile_definitions(native-e2ee-read-test PRIVATE
        WORKSPACE_NATIVE_E2EE_NODE_EXECUTABLE="${WORKSPACE_NATIVE_E2EE_NODE_EXECUTABLE}"
        WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE="${WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE}"
        WORKSPACE_NATIVE_E2EE_PEER_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tests/e2ee-peer/peer.mjs")
    set_target_properties(native-e2ee-read-test PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # #1430: the terminate guard prints backtraces via dladdr; the
        # executable must export its symbols for those frames to be named
        # instead of bare offsets in Release builds.
        target_link_options(native-e2ee-read-test PRIVATE -Wl,--export-dynamic)
    endif()
    # The 100ms responsiveness assertions measure scheduling delay; run them
    # with the original oracle and without competing CTest processes. The pulse
    # entry is registered in BOTH gate modes (issue #657): the bucketed full-gate
    # registration below deliberately excludes these two cases so they never
    # share a process with parallel bucket siblings.
    set(e2ee_pulse_cases fiveHundredAnnouncementsStayBoundedAndYield
        preparedFiveHundredRowsYieldAndOversizedWindowDropsAll)
    add_test(NAME native-native-e2ee-pulse COMMAND native-e2ee-read-test ${e2ee_pulse_cases})
    set_tests_properties(native-native-e2ee-pulse PROPERTIES RUN_SERIAL TRUE TIMEOUT 45)
    if(WORKSPACE_NATIVE_QUICK_GATE)
        add_test(NAME native-native-e2ee-read COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/parallel-qt-test.py" "$<TARGET_FILE:native-e2ee-read-test>"
            --jobs 10 --separate ${e2ee_pulse_cases})
        # A fresh CI directory has no CTestCostData.txt. Start the longest
        # headless suite early so its TLS peer waits overlap other tests.
        # Charge each worker to the limit shared with the other CTest suites.
        set_tests_properties(native-native-e2ee-read PROPERTIES COST 1000 PROCESSORS 10)
        set_tests_properties(native-native-e2ee-read PROPERTIES RESOURCE_LOCK "xdisplay")
        # Original189 cases plus42 additive observer/resolver/lifecycle/disclosure data.
        # Measured old suite359.164s + new42 focus130.768s + RT control17.018s;
        # 25% headroom rounded up to30s:660s. Individual waits stay unchanged.
        # Ceiling re-measured after the 0.42.0 upstream growth: the group runs
        # 657.58 s standalone on an idle host (issue #650), so the old 660 s
        # ceiling left ~2 s of margin and timed out the full pre-tag gate under
        # any concurrent load. Same headroom recipe as before: 657.6 s * 1.25
        # = 822 s, rounded up to 900 s. Individual waits stay unchanged.
        set_tests_properties(native-native-e2ee-read PROPERTIES TIMEOUT 900)
    else()
        # Issue #657: native-native-e2ee-read ran 650 s in CI as a single ctest
        # entry, the next critical path after the window monolith. Register it
        # as source-order-contiguous buckets generated from measured per-case
        # QtTest timings (scripts/gen-test-buckets.py), targeting ~100 s each,
        # and let the headless sync guard fail whenever a case is added without
        # regenerating the checked-in bucket list.
        include(${CMAKE_CURRENT_LIST_DIR}/tests/e2ee-read-test-buckets.cmake)
        foreach(e2ee_read_bucket RANGE 1 ${WORKSPACE_NATIVE_E2EE_READ_BUCKETS_COUNT})
            add_test(NAME native-native-e2ee-read-part${e2ee_read_bucket}
                COMMAND native-e2ee-read-test ${WORKSPACE_NATIVE_E2EE_READ_BUCKET_${e2ee_read_bucket}})
            set_tests_properties(native-native-e2ee-read-part${e2ee_read_bucket} PROPERTIES
                TIMEOUT 600 RESOURCE_LOCK "xdisplay")
        endforeach()
        foreach(e2ee_read_heavy IN LISTS WORKSPACE_NATIVE_E2EE_READ_BUCKETS_OVER)
            add_test(NAME native-native-e2ee-read-heavy-${e2ee_read_heavy}
                COMMAND native-e2ee-read-test ${e2ee_read_heavy})
            set_tests_properties(native-native-e2ee-read-heavy-${e2ee_read_heavy} PROPERTIES
                TIMEOUT 600 RESOURCE_LOCK "xdisplay")
        endforeach()
        add_test(NAME native-e2ee-read-buckets-sync
            COMMAND ${WORKSPACE_NATIVE_PYTHON3_EXECUTABLE}
                ${CMAKE_CURRENT_LIST_DIR}/tests/qt-test-buckets-sync.py
                $<TARGET_FILE:native-e2ee-read-test>
                ${CMAKE_CURRENT_LIST_DIR}/tests/e2ee-read-test-buckets.cmake
                --prefix WORKSPACE_NATIVE_E2EE_READ
                --fragments ${CMAKE_CURRENT_LIST_DIR}/tests/bucket-timings/e2ee-read
                --exclude ${e2ee_pulse_cases})
        set_tests_properties(native-e2ee-read-buckets-sync PROPERTIES TIMEOUT 30
            ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    endif()
    # Reuse the real TLS/source-JS fixture for the visible encrypted UI slice.
    # The explicit functions keep the existing core and pulse suite separate.
    add_executable(native-e2ee-ui-test tests/native-e2ee-read-test.cpp)
    target_link_libraries(native-e2ee-ui-test PRIVATE workspace-native-ui Qt6::Widgets Qt6::Test)
    target_compile_definitions(native-e2ee-ui-test PRIVATE
        WORKSPACE_NATIVE_E2EE_UI=1
        WORKSPACE_NATIVE_E2EE_NODE_EXECUTABLE="${WORKSPACE_NATIVE_E2EE_NODE_EXECUTABLE}"
        WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE="${WORKSPACE_NATIVE_E2EE_OPENSSL_EXECUTABLE}"
        WORKSPACE_NATIVE_E2EE_PEER_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/tests/e2ee-peer/peer.mjs")
    qt_add_resources(native-e2ee-ui-test native_qml
        PREFIX /workspace/qml BASE qml FILES ${native_qml_files})
    set_target_properties(native-e2ee-ui-test PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    # Issue #657: native-native-e2ee-ui ran 448-458 s in CI as a single ctest
    # entry, after the window monolith the next gate critical path. The
    # explicit UI function list moved to tests/e2ee-ui-cases.txt (running the
    # binary unfiltered would also execute the 274 core rows in the same
    # process, measured 893 s; the two suites must stay separately
    # registered). The UI list is now sliced into source-order contiguous
    # buckets generated from measured per-case QtTest timings, each
    # targeting ~100 s of CI time with its own ctest ceiling; the headless
    # sync guard fails whenever the list and the buckets drift apart.
    # Historical budget data: the explicit UI list measured 310s green and
    # 548s when failing QTRY waits added time on the GPU-less reference stand
    # (llvmpipe, bare Xvnc 1440x900 plus openbox) - issues #17/#18.
    include(${CMAKE_CURRENT_LIST_DIR}/tests/e2ee-ui-test-buckets.cmake)
    foreach(e2ee_ui_bucket RANGE 1 ${WORKSPACE_NATIVE_E2EE_UI_BUCKETS_COUNT})
        add_test(NAME native-native-e2ee-ui-part${e2ee_ui_bucket}
            COMMAND native-e2ee-ui-test ${WORKSPACE_NATIVE_E2EE_UI_BUCKET_${e2ee_ui_bucket}})
        set_tests_properties(native-native-e2ee-ui-part${e2ee_ui_bucket} PROPERTIES
            TIMEOUT 600 LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "WORKSPACE_NATIVE_TOPIC_PRELOAD=0")
    endforeach()
    foreach(e2ee_ui_heavy IN LISTS WORKSPACE_NATIVE_E2EE_UI_BUCKETS_OVER)
        add_test(NAME native-native-e2ee-ui-heavy-${e2ee_ui_heavy}
            COMMAND native-e2ee-ui-test ${e2ee_ui_heavy})
        set_tests_properties(native-native-e2ee-ui-heavy-${e2ee_ui_heavy} PROPERTIES
            TIMEOUT 600 LABELS "gui" RESOURCE_LOCK "xdisplay")
    endforeach()
    add_test(NAME native-e2ee-ui-buckets-sync
        COMMAND ${WORKSPACE_NATIVE_PYTHON3_EXECUTABLE}
            ${CMAKE_CURRENT_LIST_DIR}/tests/qt-test-buckets-sync.py
            $<TARGET_FILE:native-e2ee-ui-test>
            ${CMAKE_CURRENT_LIST_DIR}/tests/e2ee-ui-test-buckets.cmake
            --prefix WORKSPACE_NATIVE_E2EE_UI
            --fragments ${CMAKE_CURRENT_LIST_DIR}/tests/bucket-timings/e2ee-ui
            --only-file ${CMAKE_CURRENT_LIST_DIR}/tests/e2ee-ui-cases.txt)
    set_tests_properties(native-e2ee-ui-buckets-sync PROPERTIES TIMEOUT 30
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    if(UNIX AND NOT APPLE)
        # Run only against staging through verify-installed-runtime.py --probe.
        # This helper is not installed into the delivered application.
        add_executable(native-runtime-probe tests/native-runtime-probe.cpp)
        target_link_libraries(native-runtime-probe PRIVATE workspace-native-core OpenSSL::SSL Qt6::Qml)
    endif()
    option(WORKSPACE_NATIVE_PLATFORM_TESTS "Enable checks that access the real OS secure store" OFF)
    if(WORKSPACE_NATIVE_PLATFORM_TESTS)
        add_executable(secure-store-platform-test tests/secure-store-platform-test.cpp)
        target_link_libraries(secure-store-platform-test PRIVATE workspace-native-core Qt6::Test Qt6::DBus)
        add_test(NAME native-secure-store-platform COMMAND secure-store-platform-test)
        # The issue #28 scenarios add three more keyring daemon start/stop cycles
        # plus one deliberate 15 s interactive-wait sample on top of the original
        # flows, so the old 150 s ceiling no longer leaves headroom on slow hosts.
        set_tests_properties(native-secure-store-platform PROPERTIES TIMEOUT 300 LABELS "platform;secure-store")
        add_executable(native-chat-key-vault-platform-test tests/native-chat-key-vault-platform-test.cpp)
        target_link_libraries(native-chat-key-vault-platform-test PRIVATE workspace-native-core Qt6::Test)
        add_test(NAME native-chat-key-vault-platform COMMAND native-chat-key-vault-platform-test)
        set_tests_properties(native-chat-key-vault-platform PROPERTIES TIMEOUT 150 LABELS "platform;secure-store")
    endif()
    # Two-tier test gate (issue #150).
    # gui label: suites that need a real window manager (Xvnc + openbox) because
    # they measure window geometry, palette resolution or drive real input.
    # The headless quick gate runs everything else in parallel offscreen:
    #   QT_QPA_PLATFORM=offscreen ctest -j 12 -LE gui
    # RESOURCE_LOCK "xdisplay": window-driving suites must never overlap on a
    # shared display (focus and keyboard-grab races), so a parallel pre-release
    # run (DISPLAY=:30 ctest -j 6) serializes only these tests and runs the
    # remaining suites concurrently.
    set_tests_properties(native-hotkeys-ui native-native-draft-workload native-native-preferences
        PROPERTIES LABELS "gui" RESOURCE_LOCK "xdisplay")
    set_tests_properties(native-native-desktop PROPERTIES RESOURCE_LOCK "xdisplay")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT WORKSPACE_NATIVE_QUICK_GATE)
        # Chromium cannot start in the root, offscreen headless container. Run
        # only the real compositor assertion in the full gate's unprivileged
        # X11 GUI pass; normal MailStore/QML tests remain in the quick gate.
        add_test(NAME native-mail-html-gui COMMAND native-mail-test workspaceMailRendersHtmlInReader)
        set_tests_properties(native-mail-html-gui PROPERTIES TIMEOUT 45
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # #1466: open/Back race of the html reader (hidden-state JS measurement
        # vs WebEngine teardown); three cycles plus the post-reopen measurement.
        add_test(NAME native-mail-html-gui-back-race
            COMMAND native-mail-test workspaceMailHtmlReaderBackRaceSurvives)
        set_tests_properties(native-mail-html-gui-back-race PROPERTIES TIMEOUT 120
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-tall-body
            COMMAND native-mail-test workspaceMailTallHtmlBodyScrollRevealsAttachmentsTrigger)
        set_tests_properties(native-mail-html-gui-tall-body PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-min-wheel
            COMMAND native-mail-test workspaceMailMinWindowWheelOverShortHtmlBodyRevealsAttachments)
        set_tests_properties(native-mail-html-gui-min-wheel PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-inline-update
            COMMAND native-mail-test workspaceMailInlineImageUpdateReplacesInPlace)
        set_tests_properties(native-mail-html-gui-inline-update PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-forged-stash
            COMMAND native-mail-test workspaceMailHtmlIgnoresForgedStashAttributes)
        set_tests_properties(native-mail-html-gui-forged-stash PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # A sender-authored <title> must never be able to forge an
        # application reply; the witness lives here for the same reason as
        # the siblings (real Chromium compositor).
        add_test(NAME native-mail-html-gui-forged-title
            COMMAND native-mail-test workspaceMailHtmlForgedTitleCannotApplyReply)
        set_tests_properties(native-mail-html-gui-forged-title PROPERTIES TIMEOUT 90
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-remote-refresh
            COMMAND native-mail-test workspaceMailRemoteImagesSurviveInlineRefresh)
        set_tests_properties(native-mail-html-gui-remote-refresh PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witnesses on head 7058cba2 (data-URL fidelity, remote
        # background collection, sender-hidden tracking guard, author display
        # restore) - all need the real Chromium compositor.
        add_test(NAME native-mail-html-gui-data-url
            COMMAND native-mail-test workspaceMailDataUrlImagesRenderWithoutFetch)
        set_tests_properties(native-mail-html-gui-data-url PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-remote-bg
            COMMAND native-mail-test workspaceMailRemoteBackgroundImagesAutoLoad)
        set_tests_properties(native-mail-html-gui-remote-bg PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-hidden-guard
            COMMAND native-mail-test workspaceMailSenderHiddenImagesAreNeverCollected)
        set_tests_properties(native-mail-html-gui-hidden-guard PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-display-block
            COMMAND native-mail-test workspaceMailRevealedRemoteKeepsAuthorDisplayBlock)
        set_tests_properties(native-mail-html-gui-display-block PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witnesses on head 2f382462 (ancestor-hidden and
        # CSS-tiny images, hidden background references, and the
        # actual-text-part gate for the fallback notices).
        add_test(NAME native-mail-html-gui-anc-css
            COMMAND native-mail-test workspaceMailAncestorHiddenAndCssTinyImagesNeverCollected)
        set_tests_properties(native-mail-html-gui-anc-css PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-hidden-bg
            COMMAND native-mail-test workspaceMailHiddenBackgroundImagesNeverCollected)
        set_tests_properties(native-mail-html-gui-hidden-bg PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-text-notice
            COMMAND native-mail-test workspaceMailHtmlOnlyTextWithImageShowsNoPlainTextNotice)
        set_tests_properties(native-mail-html-gui-text-notice PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witnesses on head cfb90472 (opacity-hidden images,
        # and the missing rendered-size gate on background collection).
        add_test(NAME native-mail-html-gui-opacity
            COMMAND native-mail-test workspaceMailTransparentImagesNeverCollected)
        set_tests_properties(native-mail-html-gui-opacity PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-tiny-bg
            COMMAND native-mail-test workspaceMailTinyBackgroundImagesNeverCollected)
        set_tests_properties(native-mail-html-gui-tiny-bg PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witnesses on head 798b6007 (declared-zero boxes and
        # the effective-size gate on background collection).
        add_test(NAME native-mail-html-gui-zero
            COMMAND native-mail-test workspaceMailZeroSizedImagesNeverCollected)
        set_tests_properties(native-mail-html-gui-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-bg-eff
            COMMAND native-mail-test workspaceMailBackgroundEffectiveSizeGate)
        set_tests_properties(native-mail-html-gui-bg-eff PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on head 15c8c157 (native-mail-html-gui-media-zero).
        add_test(NAME native-mail-html-gui-media-zero
            COMMAND native-mail-test workspaceMailNestedRuleZeroSizeNeverCollected)
        set_tests_properties(native-mail-html-gui-media-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on head 15c8c157 (native-mail-html-gui-em-size).
        add_test(NAME native-mail-html-gui-em-size
            COMMAND native-mail-test workspaceMailEmUnitSizesJudgedInPixels)
        set_tests_properties(native-mail-html-gui-em-size PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings 3-6 on 856d1f64 (R15): statement at-rules, computable
        # calc() zeros and provable overflow clips.
        add_test(NAME native-mail-html-gui-statement-at-rules
            COMMAND native-mail-test workspaceMailStatementAtRulesNeverConcealSizeRules)
        set_tests_properties(native-mail-html-gui-statement-at-rules PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-calc-overflow
            COMMAND native-mail-test workspaceMailCalcZeroAndOverflowClipNeverCollected)
        set_tests_properties(native-mail-html-gui-calc-overflow PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on head 15c8c157 (native-mail-html-gui-clip-zero).
        add_test(NAME native-mail-html-gui-clip-zero
            COMMAND native-mail-test workspaceMailClippedTrackingPixelNeverCollected)
        set_tests_properties(native-mail-html-gui-clip-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on head 15c8c157 (native-mail-html-gui-text-refresh).
        add_test(NAME native-mail-html-gui-text-refresh
            COMMAND native-mail-test workspaceMailTextOnlyRefreshKeepsRemoteFetch)
        set_tests_properties(native-mail-html-gui-text-refresh PROPERTIES TIMEOUT 90
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on da254ef7 (native-mail-html-gui-inactive-media).
        add_test(NAME native-mail-html-gui-inactive-media
            COMMAND native-mail-test workspaceMailInactiveMediaZeroStaysCollectable)
        set_tests_properties(native-mail-html-gui-inactive-media PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on da254ef7 (native-mail-html-gui-anc-clip).
        add_test(NAME native-mail-html-gui-anc-clip
            COMMAND native-mail-test workspaceMailAncestorClipNeverCollected)
        set_tests_properties(native-mail-html-gui-anc-clip PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on da254ef7 (native-mail-html-gui-max-zero).
        add_test(NAME native-mail-html-gui-max-zero
            COMMAND native-mail-test workspaceMailMaxSizeZeroNeverCollected)
        set_tests_properties(native-mail-html-gui-max-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review-round witness on 545ede27 and e31373d6: the cascade-priority
        # size gate and the zero-area transform gate need a real compositor,
        # so both run here (the headless group self-skips them without
        # CASSI_MAIL_WEBENGINE_TEST - registering them is what keeps CI
        # exercising the fixes).
        add_test(NAME native-mail-html-gui-cascade
            COMMAND native-mail-test workspaceMailCascadeSizeGate)
        set_tests_properties(native-mail-html-gui-cascade PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-transform
            COMMAND native-mail-test workspaceMailZeroAreaTransformNeverCollected)
        set_tests_properties(native-mail-html-gui-transform PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-transform-bg
            COMMAND native-mail-test workspaceMailTransformedBackgroundNeverCollected)
        set_tests_properties(native-mail-html-gui-transform-bg PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-where-spec
            COMMAND native-mail-test workspaceMailWhereSelectorSizeJudged)
        set_tests_properties(native-mail-html-gui-where-spec PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review round on b74004bf (findings 1-5): cascade winner resolution
        # (percent sizes), original-selector matching for :where(), top-level
        # selector-list splitting and case-insensitive :WHERE() - all judged by
        # the real Chromium compositor in the reader.
        add_test(NAME native-mail-html-gui-pct-size
            COMMAND native-mail-test workspaceMailPercentSizeWinsCascadeKeepsVisibleImage)
        set_tests_properties(native-mail-html-gui-pct-size PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-pct-zero
            COMMAND native-mail-test workspaceMailPercentZeroSizeWinsCascadeHidesTracker)
        set_tests_properties(native-mail-html-gui-pct-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-where-match
            COMMAND native-mail-test workspaceMailWhereAncestorSelectorStillMatchesImage)
        set_tests_properties(native-mail-html-gui-where-match PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-is-comma
            COMMAND native-mail-test workspaceMailFunctionalSelectorCommaListScoresAsOnePart)
        set_tests_properties(native-mail-html-gui-is-comma PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-where-case
            COMMAND native-mail-test workspaceMailUpperCaseWhereContributesZeroSpecificity)
        set_tests_properties(native-mail-html-gui-where-case PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # Review round on b74004bf (CR minors): media attribute on <style>,
        # visibility override under hidden ancestors, !important priority on
        # the restored display, and the retranslate replacement trigger.
        add_test(NAME native-mail-html-gui-media-print
            COMMAND native-mail-test workspaceMailPrintMediaStyleNeverSizesScreen)
        set_tests_properties(native-mail-html-gui-media-print PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-vis-override
            COMMAND native-mail-test workspaceMailVisibleDescendantUnderHiddenAncestorIsCollected)
        set_tests_properties(native-mail-html-gui-vis-override PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-display-important
            COMMAND native-mail-test workspaceMailDisplayImportantPrioritySurvivesReveal)
        set_tests_properties(native-mail-html-gui-display-important PROPERTIES TIMEOUT 90
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-locale-retranslate
            COMMAND native-mail-test workspaceMailPlaceholderRetranslateReRunsPass)
        set_tests_properties(native-mail-html-gui-locale-retranslate PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings 1-5 on bbd81923 (round 11): cascade winner vs HTML
        # attribute, minimum overriding a zero maximum, functional-selector
        # max-argument specificity, and the individual scale property.
        add_test(NAME native-mail-html-gui-css-vs-attr
            COMMAND native-mail-test workspaceMailCssSizeBeatsZeroHtmlAttribute)
        set_tests_properties(native-mail-html-gui-css-vs-attr PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-min-over-max
            COMMAND native-mail-test workspaceMailMinSizeOverridesZeroMax)
        set_tests_properties(native-mail-html-gui-min-over-max PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-is-specificity
            COMMAND native-mail-test workspaceMailIsSelectorTakesMaxArgumentSpecificity)
        set_tests_properties(native-mail-html-gui-is-specificity PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-scale-zero
            COMMAND native-mail-test workspaceMailIndividualScaleZeroNeverCollected)
        set_tests_properties(native-mail-html-gui-scale-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings on a11d8ad9 (round 12): layer precedence, the
        # stylesheet scan coverage and fail-closed, pseudo-class specificity,
        # and the individual scale under a nondegenerate transform.
        add_test(NAME native-mail-html-gui-unlayered-layer
            COMMAND native-mail-test workspaceMailUnlayeredSizeBeatsLaterLayerRules)
        set_tests_properties(native-mail-html-gui-unlayered-layer PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings on 4cbafd58 (round 14): one shared ordinal per
        # anonymous layer; unjudged grouping at-rules fail the scan closed.
        add_test(NAME native-mail-html-gui-anon-layer
            COMMAND native-mail-test workspaceMailAnonymousLayerZeroNeverCollected)
        set_tests_properties(native-mail-html-gui-anon-layer PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-container-closed
            COMMAND native-mail-test workspaceMailUnjudgedContainerRuleFailsFetchClosed)
        set_tests_properties(native-mail-html-gui-container-closed PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings on a11d8ad9 (round 12): layer precedence, the
        # stylesheet scan coverage and fail-closed, pseudo-class specificity,
        # and the individual scale under a nondegenerate transform.
        add_test(NAME native-mail-html-gui-sheet-limit
            COMMAND native-mail-test workspaceMailZeroSizeBeyondSixteenthStyleTagNeverCollected)
        set_tests_properties(native-mail-html-gui-sheet-limit PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings on a11d8ad9 (round 12): layer precedence, the
        # stylesheet scan coverage and fail-closed, pseudo-class specificity,
        # and the individual scale under a nondegenerate transform.
        add_test(NAME native-mail-html-gui-scan-fail-closed
            COMMAND native-mail-test workspaceMailOverBudgetStyleScanFailsClosed)
        set_tests_properties(native-mail-html-gui-scan-fail-closed PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings on a11d8ad9 (round 12): layer precedence, the
        # stylesheet scan coverage and fail-closed, pseudo-class specificity,
        # and the individual scale under a nondegenerate transform.
        add_test(NAME native-mail-html-gui-pseudo-specificity
            COMMAND native-mail-test workspaceMailPseudoClassSpecificityHidesZeroTrackers)
        set_tests_properties(native-mail-html-gui-pseudo-specificity PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # exordy findings on a11d8ad9 (round 12): layer precedence, the
        # stylesheet scan coverage and fail-closed, pseudo-class specificity,
        # and the individual scale under a nondegenerate transform.
        add_test(NAME native-mail-html-gui-rotated-scale-zero
            COMMAND native-mail-test workspaceMailZeroScaleUnderRotatedTransformNeverCollected)
        set_tests_properties(native-mail-html-gui-rotated-scale-zero PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # #1377: reopening an html draft mounts the WebEngine reader preview;
        # the headless group self-skips it (CASSI_MAIL_WEBENGINE_TEST guard).
        add_test(NAME native-mail-html-gui-draft-reopen
            COMMAND native-mail-test seededHtmlDraftReopensWithBlockLedger)
        set_tests_properties(native-mail-html-gui-draft-reopen PROPERTIES TIMEOUT 90
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # #1358: reopening a saved html draft with attachment_urns mounts the
        # WebEngine reader body too; the headless group self-skips it
        # (CASSI_MAIL_WEBENGINE_TEST guard) and the GUI pass runs it here.
        add_test(NAME native-mail-html-gui-draft-reopen-attach
            COMMAND native-mail-test savedHtmlAttachmentDraftReopensWithAdoptedCard)
        set_tests_properties(native-mail-html-gui-draft-reopen-attach PROPERTIES TIMEOUT 90
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # #1603: reader view controls - the locale-aware plain/HTML toggle
        # (28x28 date-row icon button per the 09a071d4 contract update), the
        # guarded external-image auto-load (exactly one dispatch per message
        # on open, no consent control), the images-only -> no-plain-text
        # notice flip, and the localized placeholder spans for in-flight
        # remote images. All witness the live replacement pass, so the
        # headless group self-skips them (CASSI_MAIL_WEBENGINE_TEST guard).
        add_test(NAME native-mail-html-gui-view-toggle
            COMMAND native-mail-test workspaceMailReaderViewToggleSwapsBodies)
        set_tests_properties(native-mail-html-gui-view-toggle PROPERTIES TIMEOUT 120
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-image-autoload
            COMMAND native-mail-test workspaceMailExternalImagesAutoLoadFetchesOnceOnOpen)
        set_tests_properties(native-mail-html-gui-image-autoload PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-image-notices
            COMMAND native-mail-test workspaceMailImagesOnlyNoticeFlipsToNoPlainText)
        set_tests_properties(native-mail-html-gui-image-notices PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        add_test(NAME native-mail-html-gui-placeholder
            COMMAND native-mail-test workspaceMailBlockedRemoteImagesRenderPlaceholderSpans)
        set_tests_properties(native-mail-html-gui-placeholder PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_WEBENGINE_TEST=1;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu --disable-dev-shm-usage")
        # #1397/#1123: dark-mode framebuffer ink witnesses for the masked
        # mail glyphs - grabWindow only lands the MultiEffect result on a
        # real X display, so headless native-native-mail self-skips them
        # (CASSI_MAIL_INK_TEST guard) and the GUI pass runs them here.
        add_test(NAME native-mail-ink-gui
            COMMAND native-mail-test mailDarkModeReaderRespondGlyphsInkPaintsFromTokens)
        set_tests_properties(native-mail-ink-gui PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_INK_TEST=1")
        add_test(NAME native-mail-ink-gui-chevron
            COMMAND native-mail-test mailDarkModeConnectDialogChevronInkPaintsFromTokens)
        set_tests_properties(native-mail-ink-gui-chevron PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_INK_TEST=1")
        add_test(NAME native-mail-ink-gui-outbox
            COMMAND native-mail-test mailDarkModeOutboxWarningGlyphSurfaceMatchesReferenceContract)
        set_tests_properties(native-mail-ink-gui-outbox PROPERTIES TIMEOUT 60
            LABELS "gui" RESOURCE_LOCK "xdisplay"
            ENVIRONMENT "CASSI_MAIL_INK_TEST=1")
    endif()

    if(WORKSPACE_NATIVE_QUICK_GATE AND TEST native-updater-http2-deadline)
        set_tests_properties(native-updater-http2-deadline PROPERTIES COST 30)
    endif()

    get_property(registered_tests DIRECTORY PROPERTY TESTS)
    foreach(test IN LISTS registered_tests)
        get_property(labels TEST "${test}" PROPERTY LABELS)
        if(NOT "gui" IN_LIST labels)
            set_property(TEST "${test}" APPEND PROPERTY LABELS headless)
            if(WORKSPACE_NATIVE_QUICK_GATE)
                get_property(locks TEST "${test}" PROPERTY RESOURCE_LOCK)
                list(REMOVE_ITEM locks xdisplay)
                set_property(TEST "${test}" PROPERTY RESOURCE_LOCK "${locks}")
            endif()
        endif()
    endforeach()

    # Only skip binaries with exclusively window-driven tests. The Python HTTP2
    # and clipboard cases additionally invoke driver executables and preload helpers.
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        add_custom_target(native-headless-tests)
        add_custom_target(native-headless-controller-tests)
        add_custom_target(native-headless-other-tests)
        add_dependencies(native-headless-tests native-headless-controller-tests native-headless-other-tests)
        get_property(native_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
        foreach(target IN LISTS native_targets)
            if(target MATCHES "(-test|-driver)$" AND NOT
                    target MATCHES "^(native-window|native-window-chat-motion|native-e2ee-ui|native-preferences)-test$")
                if(target MATCHES "^native-controller-.*-test$")
                    add_dependencies(native-headless-controller-tests "${target}")
                else()
                    add_dependencies(native-headless-other-tests "${target}")
                endif()
            endif()
        endforeach()
        # The clipboard preload checks invoke selected slots in the transfers executable.
        add_dependencies(native-headless-other-tests native-controller-transfers-test
            native-clipboard-slow-read native-clipboard-path-race)
        # native-window-buckets-sync (headless label) verifies the checked-in
        # bucket list against the compiled QtTest function list, which only
        # needs `native-window-test -functions` — a display-free listing. The
        # window binary is normally excluded from headless builds; without this
        # dependency the sync guard dies on a missing executable in CI.
        # The e2ee-ui guard runs the same display-free `-functions` listing on
        # native-e2ee-ui-test, so that binary joins the same aggregate (#659 CI).
        add_dependencies(native-headless-other-tests native-window-test
            native-e2ee-ui-test)
    endif()
endif()

# Throwaway Jitsi embed spike for docs/NATIVE_DESKTOP_CALL_STACK.md (#160).
# Default OFF: the default build tree never sees Qt6::WebEngineQuick, and the
# spike registers nothing in CTest. Enabled only with
# -DWORKSPACE_NATIVE_CALL_SPIKE=ON in a separate build directory.
option(WORKSPACE_NATIVE_CALL_SPIKE
    "Build the throwaway Jitsi embed spike (no tests, no default-build impact)" OFF)
if(WORKSPACE_NATIVE_CALL_SPIKE)
    find_package(Qt6 REQUIRED COMPONENTS WebEngineQuick WebEngineCore)
    qt_add_executable(native-call-spike MANUAL_FINALIZATION spike/call/main.cpp)
    target_link_libraries(native-call-spike PRIVATE Qt6::Quick Qt6::WebEngineQuick Qt6::WebEngineCore)
    qt_add_resources(native-call-spike spike_call_files PREFIX /spike/call BASE spike/call FILES
        spike/call/CallSpike.qml spike/call/probe.html spike/call/jitsi.html
        spike/call/jitsi-loader-attempt.html spike/call/vendor/jitsi-external_api.js)
    qt_finalize_executable(native-call-spike)
endif()

option(WORKSPACE_NATIVE_PLATFORM_SHELL_ACCEPTANCE "Exercise the real native desktop shell" OFF)
if(WORKSPACE_NATIVE_PLATFORM_SHELL_ACCEPTANCE AND (APPLE OR WIN32))
    find_package(Qt6 REQUIRED COMPONENTS Test)
    if(APPLE)
        enable_language(OBJCXX)
        add_executable(native-platform-shell-test tests/platform-shell/macos-unread.mm)
        target_link_libraries(native-platform-shell-test PRIVATE "-framework AppKit")
    else()
        add_executable(native-platform-shell-test tests/platform-shell/windows-taskbar.cpp)
        target_link_libraries(native-platform-shell-test PRIVATE user32 shell32)
        if(MSVC)
            target_compile_options(native-platform-shell-test PRIVATE /utf-8)
        endif()
    endif()
    target_link_libraries(native-platform-shell-test PRIVATE workspace-native-core workspace-native-desktop Qt6::Test)
endif()

# Check the final direct dependencies after all platform-specific additions.
get_target_property(message_time_links workspace-message-time LINK_LIBRARIES)
if(NOT "${message_time_links}" STREQUAL "Qt6::Core")
    message(FATAL_ERROR "Message time formatting must depend only on Qt Core: ${message_time_links}")
endif()
set(message_time_view "${CMAKE_CURRENT_SOURCE_DIR}/qml/messages/time/MessageTimeView.qml")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${message_time_view}")
file(STRINGS "${message_time_view}" message_time_imports REGEX "^[ 	]*import[ 	]+")
foreach(message_time_import IN LISTS message_time_imports)
    if(NOT message_time_import MATCHES "^import (QtQuick|QtQuick[.]Controls)$")
        message(FATAL_ERROR "Unexpected dependency in the message time view: ${message_time_import}")
    endif()
endforeach()
