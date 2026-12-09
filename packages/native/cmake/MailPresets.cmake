# #1442 (exo-review finding 4859049313): embed the mail provider preset JSON
# through a generated header instead of a quoted compile definition. A JSON
# array of objects carries its own double quotes; wrapping it in a "..." macro
# value breaks the C++ token grammar before the parser ever sees it. A raw
# string literal with a dedicated delimiter keeps arbitrary valid JSON intact.
#
# This file is dual-use: the main build includes() it after setting the three
# variables below, and tests/mail-presets-channel-test.py runs it standalone
# with `cmake -P` to cover a NON-EMPTY configured build.
#
# Expected variables:
#   WORKSPACE_NATIVE_MAIL_PRESETS        - the raw JSON input (may be empty)
#   WORKSPACE_NATIVE_MAIL_PRESETS_TEMPLATE - path to mail-presets-json.h.in
#   WORKSPACE_NATIVE_MAIL_PRESETS_OUTPUT   - path of the generated header

if(WORKSPACE_NATIVE_MAIL_PRESETS MATCHES "\\)WNPRES\"")
    message(FATAL_ERROR
        "WORKSPACE_NATIVE_MAIL_PRESETS must not contain the raw-string closing sequence )WNPRES\"")
endif()
if(WORKSPACE_NATIVE_MAIL_PRESETS STREQUAL "")
    set(native_mail_presets_literal "\"\"")
else()
    set(native_mail_presets_literal "R\"WNPRES(${WORKSPACE_NATIVE_MAIL_PRESETS})WNPRES\"")
endif()
get_filename_component(native_mail_presets_out_dir "${WORKSPACE_NATIVE_MAIL_PRESETS_OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${native_mail_presets_out_dir}")
# @ONLY: only @native_mail_presets_literal@ is substituted; the JSON body is
# copied verbatim (no ${} or backslash interpretation by configure_file).
configure_file("${WORKSPACE_NATIVE_MAIL_PRESETS_TEMPLATE}"
    "${WORKSPACE_NATIVE_MAIL_PRESETS_OUTPUT}" @ONLY)
