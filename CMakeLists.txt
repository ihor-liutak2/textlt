cmake_minimum_required(VERSION 3.14)

# CMP0091 must be set before enabling C/C++ so CMAKE_MSVC_RUNTIME_LIBRARY is
# honored by Visual Studio generators.
if(POLICY CMP0091)
  cmake_policy(SET CMP0091 NEW)
endif()

project(textlt VERSION 1.3.0 LANGUAGES C CXX)

if(CMAKE_VERSION VERSION_LESS 4.2.3)
  message(FATAL_ERROR "Building TextLT with Formulon requires CMake 4.2.3 or newer.")
endif()

include(GNUInstallDirs)

enable_testing()

# Use extraction-time timestamps for URL-based FetchContent downloads.
if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()

if(MSVC)
  add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
  # Match the static vcpkg triplet used in CI so the executable and bundled
  # dependencies do not mix `/MT` and `/MD` runtimes.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
   AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 15)
  message(FATAL_ERROR "Building TextLT on Linux with GCC requires GCC 15 or newer.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Fetch lightweight TUI dependencies.
include(FetchContent)

FetchContent_Declare(ftxui
  GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
  GIT_TAG v7.0.3
  # Preserve Ctrl+H as a distinct event so it remains configurable instead of
  # being normalized to Backspace by FTXUI's terminal input parser.
  PATCH_COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/ftxui-v7-shortcuts.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
    COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/ftxui-v7-alt-utf8.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
    COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/ftxui-v7-paste.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
)

FetchContent_MakeAvailable(ftxui)

FetchContent_Declare(pugixml
  GIT_REPOSITORY https://github.com/zeux/pugixml.git
  GIT_TAG v1.16
)
FetchContent_MakeAvailable(pugixml)

# Remote/network support uses the external curl executable at runtime.
# No curl development library is required for building TextLT.

# Archive extraction support.
find_package(LibArchive QUIET)

if(LibArchive_FOUND)
  # FindLibArchive caches one path even for multi-config vcpkg builds.
  # Keep vcpkg's transitive dependencies and match /MTd only in Debug.
  if(MSVC AND VCPKG_TARGET_TRIPLET AND TARGET LibArchive::LibArchive)
    set(_archive_root "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
    if(LibArchive_LIBRARY STREQUAL "${_archive_root}/debug/lib/archive.lib" OR
       LibArchive_LIBRARY STREQUAL "${_archive_root}/lib/archive.lib")
      set_target_properties(LibArchive::LibArchive PROPERTIES
        IMPORTED_LOCATION "${_archive_root}/lib/archive.lib"
        IMPORTED_LOCATION_DEBUG "${_archive_root}/debug/lib/archive.lib"
      )
    endif()
    unset(_archive_root)
  endif()
  message(STATUS "TextLT: libarchive found")
  message(STATUS "TextLT: libarchive version: ${LibArchive_VERSION}")
else()
  message(FATAL_ERROR
    "TextLT: libarchive development files were not found.\n"
    "Install on Debian/Ubuntu/MX Linux:\n"
    "  sudo apt install libarchive-dev\n"
  )
endif()

# Portable Lua runtime for configurable text processors.
# Keep Lua embedded in the build so users do not need system Lua dev packages.
# Sourced from the vendored tarball: www.lua.org is intermittently unreachable,
# which previously broke release builds at configure time.
FetchContent_Declare(lua55
  URL ${CMAKE_CURRENT_SOURCE_DIR}/third_party/lua-5.5.1.tar.gz
  URL_HASH SHA256=1c4b4068d67061f2a2231ad2b5422e77acea1487ea9890f6320af614f4373dce
)
FetchContent_MakeAvailable(lua55)

set(LUA55_SRC_DIR ${lua55_SOURCE_DIR}/src)

add_library(lua55 STATIC
  ${LUA55_SRC_DIR}/lapi.c
  ${LUA55_SRC_DIR}/lauxlib.c
  ${LUA55_SRC_DIR}/lbaselib.c
  ${LUA55_SRC_DIR}/lcode.c
  ${LUA55_SRC_DIR}/lctype.c
  ${LUA55_SRC_DIR}/ldebug.c
  ${LUA55_SRC_DIR}/ldo.c
  ${LUA55_SRC_DIR}/ldump.c
  ${LUA55_SRC_DIR}/lfunc.c
  ${LUA55_SRC_DIR}/lgc.c
  ${LUA55_SRC_DIR}/llex.c
  ${LUA55_SRC_DIR}/lmathlib.c
  ${LUA55_SRC_DIR}/lmem.c
  ${LUA55_SRC_DIR}/lobject.c
  ${LUA55_SRC_DIR}/lopcodes.c
  ${LUA55_SRC_DIR}/lparser.c
  ${LUA55_SRC_DIR}/lstate.c
  ${LUA55_SRC_DIR}/lstring.c
  ${LUA55_SRC_DIR}/lstrlib.c
  ${LUA55_SRC_DIR}/ltable.c
  ${LUA55_SRC_DIR}/ltablib.c
  ${LUA55_SRC_DIR}/ltm.c
  ${LUA55_SRC_DIR}/lundump.c
  ${LUA55_SRC_DIR}/lutf8lib.c
  ${LUA55_SRC_DIR}/lvm.c
  ${LUA55_SRC_DIR}/lzio.c
)

target_include_directories(lua55 PUBLIC ${LUA55_SRC_DIR})

if(UNIX)
  target_link_libraries(lua55 PUBLIC m)
endif()

message(STATUS "TextLT: embedded Lua 5.5.1 enabled")

# Thread support.
find_package(Threads QUIET)

if(Threads_FOUND)
  message(STATUS "TextLT: Threads support found")
else()
  message(FATAL_ERROR
    "TextLT: thread support was not found.\n"
    "Install compiler/build tools on Debian/Ubuntu/MX Linux:\n"
    "  sudo apt install build-essential\n"
  )
endif()

# Embedded localhost HTTP server for the persistent Piper service.
if(CMAKE_VERSION VERSION_LESS 3.18)
  # SOURCE_SUBDIR, used below to populate without adding CivetWeb's own CMake
  # project, was added in CMake 3.18. Keep the legacy path for older CMake.
  FetchContent_Declare(civetweb
    GIT_REPOSITORY https://github.com/civetweb/civetweb.git
    GIT_TAG v1.16
    PATCH_COMMAND
      ${CMAKE_COMMAND}
        -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/civetweb-v1.16-default-init-return.patch
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
  )
  FetchContent_GetProperties(civetweb)
  if(NOT civetweb_POPULATED)
    FetchContent_Populate(civetweb)
  endif()
else()
  FetchContent_Declare(civetweb
    GIT_REPOSITORY https://github.com/civetweb/civetweb.git
    GIT_TAG v1.16
    SOURCE_SUBDIR textlt-populate-only
    PATCH_COMMAND
      ${CMAKE_COMMAND}
        -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/civetweb-v1.16-default-init-return.patch
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
  )
  FetchContent_MakeAvailable(civetweb)
endif()

add_library(textlt_civetweb STATIC
  ${civetweb_SOURCE_DIR}/src/civetweb.c
)

target_include_directories(textlt_civetweb PUBLIC
  ${civetweb_SOURCE_DIR}/include
)
target_include_directories(textlt_civetweb PRIVATE
  ${civetweb_SOURCE_DIR}/src
)
target_compile_definitions(textlt_civetweb PRIVATE
  NO_SSL
  NO_CGI
  NO_FILES
  NO_CACHING
)
target_link_libraries(textlt_civetweb PUBLIC Threads::Threads)
if(WIN32)
  target_compile_definitions(textlt_civetweb PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
  )
  target_link_libraries(textlt_civetweb PUBLIC ws2_32)
endif()

add_executable(textlt-piper-server
  tools/piper_server/textlt_piper_server.cpp
)
target_include_directories(textlt-piper-server PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_link_libraries(textlt-piper-server PRIVATE textlt_civetweb)



add_subdirectory(connect)

add_executable(textlt
  connect/ui/connect_workspace.cpp
  connect/ui/connect_conversations.cpp
  connect/ui/connect_settings.cpp
  connect/ui/connect_profiles.cpp
  connect/ui/network_diagnostics.cpp
  connect/ui/textlt_diagnostics.cpp
  connect/ui/connect_structured.cpp
  connect/ui/download_destination.cpp
  src/app_connect.cpp
  src/connect_content.cpp
  src/modals/modal_connect_settings.cpp
  src/modals/modal_telegram_settings.cpp
  src/modals/modal_irc_settings.cpp
  src/irc/irc_settings.cpp
  src/modals/modal_textlt_config.cpp
  src/app.cpp
  src/notification_manager.cpp
  src/notification_overlay.cpp
  src/app_command_registry.cpp
  src/app_event_dispatcher.cpp
  src/app_commands.cpp
  src/layout_controller.cpp
  src/app_modals.cpp
  src/app_menu_actions.cpp
  src/app_file_actions.cpp
  src/app_document_actions.cpp
  src/app_tts_actions.cpp
  src/app_distraction_actions.cpp
  src/app_workspace.cpp
  src/app_resources.cpp
  src/app_projects.cpp
  src/app_view.cpp
  src/app_notes_actions.cpp
  src/app_actions_actions.cpp
  src/app_find_replace.cpp
  src/find_replace/literal_matcher.cpp
  src/app_editor_context_menu.cpp
  src/shortcut_key.cpp
  src/shortcut_registry.cpp
  src/shortcut_store.cpp
  src/custom_processor_builder.cpp
  src/cloud_tts_pipeline.cpp
  src/builtin_text_processors.cpp
  src/distraction_mode_controller.cpp
  src/config_manager.cpp
  src/context_menu_component.cpp
  src/project_store.cpp
  src/ai/ai_backend.cpp
  src/curl_manager.cpp
  src/editor_config.cpp
  src/editor_component.cpp
  src/editor_events.cpp
  src/editor_input_controller.cpp
  src/editor_keymap.cpp
  src/editor_mouse.cpp
  src/editor_utils.cpp
  src/editor_viewport.cpp
  src/editor/editor_viewport.cpp
  src/editor/text_buffer.cpp
  src/editor/document_session.cpp
  src/editor/document_session_content.cpp
  src/editor/document_session_cursor.cpp
  src/editor/document_session_editing.cpp
  src/editor/document_session_history.cpp
  src/editor/document_session_selection.cpp
  src/editor/document_session_transform.cpp
  src/editor/document_workspace.cpp
  src/editor/document_file_controller.cpp
  src/editor/clipboard_controller.cpp
  src/editor/clipboard_input.cpp
  src/notes/note_document.cpp
  src/notes/markdown_importer.cpp
  src/notes/note_serializer.cpp
  src/notes/note_repository.cpp
  src/notes/note_session.cpp
  src/notes/notes_context_menu.cpp
  src/notes/notes_workspace_component.cpp
  src/actions/action_model.cpp
  src/actions/action_variable_resolver.cpp
  src/modals/modal_action_variables.cpp
  src/modals/action_function_builder.cpp
  src/actions/action_config_importer.cpp
  src/actions/action_serializer.cpp
  src/actions/action_repository.cpp
  src/actions/actions_workspace_component.cpp
  src/actions/action_snapshot.cpp
  src/actions/actions_context_menu.cpp
  src/find_replace/editor_find_target.cpp
  src/find_replace/notes_find_target.cpp
  src/find_replace/actions_find_target.cpp
  src/find_replace/spreadsheet_find_target.cpp
  src/find_replace/find_replace_panel.cpp
  src/file_utils.cpp
  src/git_manager.cpp
  src/git_manager_stash.cpp
  src/history_manager.cpp
  src/lexers/c_family_lexer.cpp
  src/lexers/config_script_lexer.cpp
  src/lexers/database_lexer.cpp
  src/lexers/web_lexer.cpp
  src/main.cpp
  src/startup_check.cpp
  src/menu_bar.cpp
  src/modals/assistant_modals.cpp
  src/modals/assistant_download_progress.cpp
  src/modals/assistant_modals_tts.cpp
  src/modals/assistant_modals_server.cpp
  src/modals/help_dialog.cpp
  src/modals/modal_action_editor.cpp
  src/modals/modal_ai_settings.cpp
  src/modals/modal_quick_ai.cpp
  src/modals/modal_git.cpp
  src/modals/modal_git_stash.cpp
  src/modals/modal_git_settings.cpp
  src/modals/modal_git_status_diff_commit.cpp
  src/modals/modal_git_branches_server.cpp
  src/modals/modal_git_remote_tags.cpp
  src/modals/modal_git_confirm.cpp
  src/modals/modal_git_compare.cpp
  src/modals/modal_git_utils.cpp
  src/modals/modal_recent_files.cpp
  src/modals/modal_sidebar_shortcuts.cpp
  src/modals/modal_text_statistics.cpp
  src/modals/modal_tts.cpp
  src/modals/modal_view_layout.cpp
  src/modals/modal_project_management.cpp
  src/modals/modal_distraction_options.cpp
  src/modals/modal_theme_colors.cpp
  src/modals/modal_window.cpp
  src/modals/theme_dialog.cpp
  src/modals/unsaved_changes_dialog.cpp
  src/modals/modal_search_files.cpp
  src/modals/modal_files.cpp
  src/modals/modal_keyboard_shortcuts.cpp
  src/modals/modal_custom_processor_builder.cpp
  src/json_tools.cpp
  src/modals/modal_json_tools.cpp
  src/modals/modal_text_processors.cpp
  src/piper_manager.cpp
  src/tts_audio_player.cpp
  src/remote/remote_connection_config.cpp
  src/remote/remote_config_store.cpp
  src/remote/remote_oauth_token_store.cpp
  src/remote/remote_http_client.cpp
  src/remote/remote_dropbox_provider.cpp
  src/remote/remote_command_runner.cpp
  src/remote/remote_local_provider.cpp
  src/remote/remote_sftp_provider.cpp
  src/remote/remote_ssh_config.cpp
  src/remote/remote_ftps_provider.cpp
  src/remote/remote_provider_factory.cpp
  src/remote/modal_remote_connections.cpp
  src/remote/modal_remote_files.cpp
  src/sidebar_component.cpp
  src/open_files_bar.cpp
  src/syntax_highlighter.cpp
  src/telegram/telegram_http_api.cpp
  src/telegram/telegram_provider.cpp
  src/telegram/telegram_settings_store.cpp
  src/top_bar_row.cpp
  src/bottom_bar_row.cpp
  src/terminal_flow_control_guard.cpp
  src/text_transformer.cpp
  src/text_importer.cpp
  src/text_parser_lua_engine.cpp
  src/text_parser_manager.cpp
  src/theme.cpp
  src/file_manager.cpp
  src/sheet/spreadsheet_session.cpp
  src/sheet/spreadsheet_formula_copy.cpp
  src/sheet/spreadsheet_axes.cpp
  src/sheet/spreadsheet_sort.cpp
  src/sheet/spreadsheet_table.cpp
  src/modals/modal_sheet_table.cpp
  src/app_spreadsheet_axes.cpp
  src/sheet/cell_fill_series.cpp
  src/sheet/cell_number_format.cpp
  src/sheet/spreadsheet_native.cpp
  src/sheet/pivot_calculation.cpp
  src/modals/modal_pivot_table.cpp
  src/modals/pivot_condition_editor.cpp
  src/modals/modal_sheet_function.cpp
  src/modals/modal_sheet_sort.cpp
  src/modals/modal_chart.cpp
  src/sheet/spreadsheet_component.cpp
  src/sheet/spreadsheet_component/display.cpp
  src/sheet/spreadsheet_component/fill.cpp
  src/sheet/spreadsheet_component/grid.cpp
  src/sheet/spreadsheet_component/mouse.cpp
  src/sheet/spreadsheet_component/selection.cpp
  src/sheet/spreadsheet_component/tabs.cpp
  src/sheet/spreadsheet_view_settings.cpp
  src/sheet/spreadsheet_rename.cpp
  src/sheet/spreadsheet_cell_format.cpp
  src/search_in_files.cpp
)

set_property(SOURCE src/modals/modal_sheet_function.cpp APPEND PROPERTY
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/resources")
set_property(SOURCE src/modals/action_function_builder.cpp APPEND PROPERTY
  INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/resources")

target_include_directories(textlt PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/connect/ui
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
  ${LibArchive_INCLUDE_DIRS}
)

target_compile_definitions(textlt PRIVATE
  TEXTLT_VERSION="${PROJECT_VERSION}"
)

target_link_libraries(textlt PRIVATE
  textlt::connect
  ftxui::screen
  ftxui::dom
  ftxui::component
  pugixml::pugixml
  ${LibArchive_LIBRARIES}
  lua55
  Threads::Threads
)

set(FM_BUILD_TESTING OFF)
set(FM_BUILD_CLI OFF)
FetchContent_Declare(formulon
  GIT_REPOSITORY https://github.com/libraz/formulon.git
  GIT_TAG 5b8a25d13c67f374ec68cc34e1323d445355b5a2 # v0.21.0
  PATCH_COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/formulon-v0.21.0-pugixml.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
    COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/formulon-v0.21.0-xlsb-cf.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
    COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/formulon-v0.21.0-xlsb-cf-x14.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
    COMMAND
    ${CMAKE_COMMAND}
      -DPATCH_FILE=${CMAKE_CURRENT_SOURCE_DIR}/patches/formulon-v0.21.0-pivot-layout-gcc11.patch
      -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/apply_patch_once.cmake
)
# Formulon forces static linkage for its dependencies. Keep the parent
# project's shared-library preference across reconfiguration.
block(SCOPE_FOR VARIABLES)
  get_property(textlt_shared_libs CACHE BUILD_SHARED_LIBS PROPERTY VALUE)
  set(BUILD_SHARED_LIBS OFF)
  FetchContent_MakeAvailable(formulon)
  if(MSVC AND TARGET formulon_core)
    # Formulon's /EHs-c- conflicts with both CMake's /EHsc default and
    # exception handlers used by the MSVC standard library. Keep /EHsc.
    get_target_property(_textlt_formulon_options formulon_core COMPILE_OPTIONS)
    list(REMOVE_ITEM _textlt_formulon_options /EHs-c-)
    set_property(TARGET formulon_core PROPERTY COMPILE_OPTIONS "${_textlt_formulon_options}")

    # Formulon uses GNU's noinline attribute in several translation units.
    # Preserve its intent using the MSVC spelling instead of ignoring it.
    get_target_property(_textlt_formulon_source_dir formulon_core SOURCE_DIR)
    file(GLOB_RECURSE _textlt_formulon_cpp_sources
      "${_textlt_formulon_source_dir}/src/*.cpp")
    foreach(_textlt_source IN LISTS _textlt_formulon_cpp_sources)
      file(READ "${_textlt_source}" _textlt_source_before)
      string(REPLACE "[[gnu::noinline]]" "__declspec(noinline)"
        _textlt_source_after "${_textlt_source_before}")
      if(NOT "${_textlt_source_before}" STREQUAL "${_textlt_source_after}")
        file(WRITE "${_textlt_source}" "${_textlt_source_after}")
      endif()
    endforeach()

    # The byte operands are promoted to int, while the conditional's 0U
    # makes its result unsigned. Avoid MSVC C4389 on this mixed comparison.
    set(_textlt_pivot_cache_source
      "${_textlt_formulon_source_dir}/src/io/xlsb/pivot_cache_definition_records.cpp")
    file(READ "${_textlt_pivot_cache_source}" _textlt_pivot_cache_text)
    set(_textlt_pivot_cache_original
      "!= (records_rel ? kCacheRecordsRelPresent : 0U) ||")
    set(_textlt_pivot_cache_fixed
      "!= static_cast<std::uint8_t>(records_rel ? kCacheRecordsRelPresent : 0U) ||")
    string(FIND "${_textlt_pivot_cache_text}" "${_textlt_pivot_cache_original}"
      _textlt_pivot_cache_original_pos)
    string(FIND "${_textlt_pivot_cache_text}" "${_textlt_pivot_cache_fixed}"
      _textlt_pivot_cache_fixed_pos)
    if(_textlt_pivot_cache_original_pos GREATER_EQUAL 0)
      string(REPLACE "${_textlt_pivot_cache_original}" "${_textlt_pivot_cache_fixed}"
        _textlt_pivot_cache_text "${_textlt_pivot_cache_text}")
      file(WRITE "${_textlt_pivot_cache_source}" "${_textlt_pivot_cache_text}")
    elseif(_textlt_pivot_cache_fixed_pos LESS 0)
      message(FATAL_ERROR
        "Unexpected Formulon pivot cache source; cannot apply MSVC C4389 fix")
    endif()

    # MSVC C4125 warns when a decimal digit immediately follows an octal
    # escape. Adjacent literals preserve the table bytes while ending the
    # escape before the digit.
    set(_textlt_locale_names_source
      "${_textlt_formulon_source_dir}/src/eval/locale_function_names.cpp")
    file(READ "${_textlt_locale_names_source}" _textlt_locale_names_text)
    set(_textlt_octal_2302 [=[\2302]=])
    set(_textlt_octal_2302_fixed [=[\230" "2]=])
    string(FIND "${_textlt_locale_names_text}" "${_textlt_octal_2302}"
      _textlt_octal_2302_pos)
    string(FIND "${_textlt_locale_names_text}" "${_textlt_octal_2302_fixed}"
      _textlt_octal_2302_fixed_pos)
    if(_textlt_octal_2302_pos GREATER_EQUAL 0)
      string(REPLACE "${_textlt_octal_2302}" "${_textlt_octal_2302_fixed}"
        _textlt_locale_names_text "${_textlt_locale_names_text}")
    elseif(_textlt_octal_2302_fixed_pos LESS 0)
      message(FATAL_ERROR
        "Unexpected Formulon locale name source; cannot apply MSVC C4125 fix")
    endif()
    set(_textlt_octal_231360 [=[\231360]=])
    set(_textlt_octal_231360_fixed [=[\231" "360]=])
    string(FIND "${_textlt_locale_names_text}" "${_textlt_octal_231360}"
      _textlt_octal_231360_pos)
    string(FIND "${_textlt_locale_names_text}" "${_textlt_octal_231360_fixed}"
      _textlt_octal_231360_fixed_pos)
    if(_textlt_octal_231360_pos GREATER_EQUAL 0)
      string(REPLACE "${_textlt_octal_231360}" "${_textlt_octal_231360_fixed}"
        _textlt_locale_names_text "${_textlt_locale_names_text}")
    elseif(_textlt_octal_231360_fixed_pos LESS 0)
      message(FATAL_ERROR
        "Unexpected Formulon locale name source; cannot apply MSVC C4125 fix")
    endif()
    file(WRITE "${_textlt_locale_names_source}" "${_textlt_locale_names_text}")
  endif()
  # PCRE2 10.49 proves availableK fits in uint32_t before this assignment,
  # but MSVC does not infer that from the preceding bounds check.
  if(MSVC AND TARGET pcre2-8-static)
    get_target_property(_textlt_pcre2_source_dir pcre2-8-static SOURCE_DIR)
    set(_textlt_pcre2_dfa_match "${_textlt_pcre2_source_dir}/src/pcre2_dfa_match.c")
    file(READ "${_textlt_pcre2_dfa_match}" _textlt_pcre2_dfa_match_source)
    string(FIND "${_textlt_pcre2_dfa_match_source}" "newsizeK = availableK;" _textlt_pcre2_cast_pos)
    if(_textlt_pcre2_cast_pos GREATER_EQUAL 0)
      string(REPLACE "newsizeK = availableK;" "newsizeK = (uint32_t)availableK;"
        _textlt_pcre2_dfa_match_source "${_textlt_pcre2_dfa_match_source}")
      file(WRITE "${_textlt_pcre2_dfa_match}" "${_textlt_pcre2_dfa_match_source}")
    elseif(NOT _textlt_pcre2_dfa_match_source MATCHES "newsizeK = [(]uint32_t[)]availableK;")
      message(FATAL_ERROR "Unexpected PCRE2 pcre2_dfa_match.c source; cannot apply C4267 fix")
    endif()
  endif()
  if(DEFINED textlt_shared_libs)
    set(BUILD_SHARED_LIBS "${textlt_shared_libs}" CACHE BOOL "Build shared libraries" FORCE)
  else()
    unset(BUILD_SHARED_LIBS CACHE)
  endif()
endblock()

target_sources(textlt PRIVATE
  src/sheet/formulon_graphics.cpp
  src/sheet/cell_visuals.cpp
  src/modals/modal_cell_visuals.cpp
  src/sheet/chart_editor.cpp
  src/sheet/formulon_check.cpp
  src/sheet/formulon_workbook.cpp)
add_library(textlt_graphics STATIC src/graphics/document.cpp)
target_include_directories(textlt_graphics PUBLIC src)
add_library(textlt_graphics_ftxui STATIC src/graphics/renderer.cpp)
target_link_libraries(textlt_graphics_ftxui PUBLIC textlt_graphics ftxui::dom)
target_link_libraries(textlt PRIVATE textlt_graphics_ftxui)
target_link_libraries(textlt PRIVATE formulon_static)
# The copy transform extends Formulon's parser interface, which is built without RTTI.
if(MSVC)
  set_source_files_properties(src/sheet/spreadsheet_formula_copy.cpp PROPERTIES COMPILE_OPTIONS /GR-)
else()
  set_source_files_properties(src/sheet/spreadsheet_formula_copy.cpp PROPERTIES COMPILE_OPTIONS -fno-rtti)
endif()
add_executable(textlt_graphics_test tests/graphics_test.cpp)
target_link_libraries(textlt_graphics_test PRIVATE textlt_graphics_ftxui)
add_test(NAME textlt_graphics_test COMMAND textlt_graphics_test)

add_test(NAME textlt_formulon_check COMMAND textlt --formulon-check)

install(TARGETS textlt RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(TARGETS textlt-piper-server RUNTIME DESTINATION ${CMAKE_INSTALL_DATADIR}/textlt/piper/bin)
if(UNIX)
  install(PROGRAMS
    scripts/textlt-install-runtime-deps.sh
    scripts/textlt-install-piper-server.sh
    DESTINATION ${CMAKE_INSTALL_BINDIR}
  )
endif()

if(WIN32)
  install(FILES
    scripts/textlt-install-runtime-deps.ps1
    DESTINATION ${CMAKE_INSTALL_BINDIR}
  )
endif()
install(DIRECTORY themes DESTINATION ${CMAKE_INSTALL_DATADIR}/textlt)
install(DIRECTORY text_processors DESTINATION ${CMAKE_INSTALL_DATADIR}/textlt)

if(WIN32)
  target_compile_definitions(textlt PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _CRT_SECURE_NO_WARNINGS
  )
  target_link_libraries(textlt PRIVATE shell32 ole32 advapi32 user32 iphlpapi)
  if(MINGW)
    target_link_options(textlt PRIVATE -municode)
  endif()
endif()

add_executable(textlt_document_navigation_test
  tests/document_navigation_test.cpp
  src/editor/editor_viewport.cpp
  src/editor/document_session.cpp
  src/editor/document_session_content.cpp
  src/editor/document_session_cursor.cpp
  src/editor/document_session_history.cpp
  src/editor/document_session_selection.cpp
  src/editor/text_buffer.cpp
  src/editor_utils.cpp
  src/history_manager.cpp
)

add_executable(textlt_connect_workspace_layout_test
  tests/connect_workspace_layout_test.cpp
)
target_include_directories(textlt_connect_workspace_layout_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/connect/ui
)

add_executable(textlt_telegram_provider_test
  tests/telegram_provider_test.cpp
  connect/ui/download_destination.cpp
  src/editor_config.cpp
  src/telegram/telegram_provider.cpp
  src/telegram/telegram_settings_store.cpp
)
target_include_directories(textlt_telegram_provider_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/connect/include
  ${CMAKE_CURRENT_SOURCE_DIR}/connect/ui
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_link_libraries(textlt_telegram_provider_test PRIVATE
  Threads::Threads
  ftxui::component
)

add_executable(textlt_editor_context_menu_test
  tests/editor_context_menu_test.cpp
  src/context_menu_component.cpp
  src/editor/editor_viewport.cpp
  src/editor/document_session.cpp
  src/editor/document_session_content.cpp
  src/editor/document_session_cursor.cpp
  src/editor/document_session_history.cpp
  src/editor/document_session_selection.cpp
  src/editor/document_session_transform.cpp
  src/editor/text_buffer.cpp
  src/editor_utils.cpp
  src/history_manager.cpp
  src/text_transformer.cpp
)
target_include_directories(textlt_editor_context_menu_test PRIVATE src)
target_link_libraries(textlt_editor_context_menu_test PRIVATE ftxui::component)

add_executable(textlt_open_files_bar_test
  tests/open_files_bar_test.cpp
  src/open_files_bar.cpp
  src/context_menu_component.cpp
  src/editor/document_workspace.cpp
  src/editor/editor_viewport.cpp
  src/editor/document_session.cpp
  src/editor/document_session_content.cpp
  src/editor/document_session_cursor.cpp
  src/editor/document_session_history.cpp
  src/editor/document_session_selection.cpp
  src/editor/text_buffer.cpp
  src/editor_utils.cpp
  src/history_manager.cpp
  src/theme.cpp
)
target_include_directories(textlt_open_files_bar_test PRIVATE src third_party)
target_link_libraries(textlt_open_files_bar_test PRIVATE ftxui::component)

add_executable(textlt_theme_customization_test
  tests/theme_customization_test.cpp
  src/theme.cpp
)

add_executable(textlt_text_importer_test
  tests/text_importer_test.cpp
  src/text_importer.cpp
)

add_executable(textlt_ai_backend_utils_test
  tests/ai_backend_utils_test.cpp
  src/ai/ai_backend.cpp
  src/remote/remote_http_client.cpp
  src/remote/remote_command_runner.cpp
)

add_executable(textlt_remote_command_runner_streaming_test
  tests/remote_command_runner_streaming_test.cpp
  src/remote/remote_command_runner.cpp
)

add_executable(textlt_document_paragraph_processor_test
  tests/document_paragraph_processor_test.cpp
  src/editor/document_session.cpp
  src/editor/document_session_content.cpp
  src/editor/document_session_cursor.cpp
  src/editor/document_session_editing.cpp
  src/editor/document_session_history.cpp
  src/editor/document_session_selection.cpp
  src/editor/text_buffer.cpp
  src/editor_utils.cpp
  src/history_manager.cpp
)

add_executable(textlt_keyboard_shortcuts_test
  tests/keyboard_shortcuts_test.cpp
)

add_executable(textlt_terminal_alt_utf8_test
  tests/terminal_alt_utf8_test.cpp
  src/editor/clipboard_input.cpp
)

add_executable(textlt_syntax_highlighter_test
  tests/syntax_highlighter_test.cpp
  src/syntax_highlighter.cpp
  src/lexers/c_family_lexer.cpp
  src/lexers/config_script_lexer.cpp
  src/lexers/database_lexer.cpp
  src/lexers/web_lexer.cpp
)

add_executable(textlt_quick_text_panel_test
  tests/quick_text_panel_test.cpp
  src/editor/clipboard_input.cpp
  src/modals/modal_text_processors.cpp
  src/modals/modal_window.cpp
  src/text_parser_manager.cpp
  src/text_parser_lua_engine.cpp
  src/builtin_text_processors.cpp
  src/text_transformer.cpp
  src/app_resources.cpp
  src/editor_config.cpp
  src/theme.cpp
)
target_include_directories(textlt_quick_text_panel_test PRIVATE src third_party)
target_link_libraries(textlt_quick_text_panel_test PRIVATE ftxui::component lua55)
add_test(NAME textlt_quick_text_panel_test COMMAND textlt_quick_text_panel_test)
add_test(NAME textlt_json_processor_popup_test COMMAND textlt_quick_text_panel_test --json)
add_test(NAME textlt_quick_json_tab_test COMMAND textlt_quick_text_panel_test --quick-json)

add_executable(textlt_json_tools_test
  tests/json_tools_test.cpp
  src/json_tools.cpp
  src/builtin_text_processors.cpp
  src/text_transformer.cpp
)
target_include_directories(textlt_json_tools_test PRIVATE src third_party)
add_test(NAME textlt_json_tools_test COMMAND textlt_json_tools_test)

add_executable(textlt_builtin_text_processors_test
  tests/builtin_text_processors_test.cpp
  src/builtin_text_processors.cpp
  src/text_transformer.cpp
)

add_executable(textlt_app_command_registry_test
  tests/app_command_registry_test.cpp
  src/app_command_registry.cpp
)

add_executable(textlt_note_storage_test
  tests/note_storage_test.cpp
  src/notes/note_document.cpp
  src/notes/note_serializer.cpp
  src/notes/note_repository.cpp
)

add_executable(textlt_action_repository_test
  tests/action_repository_test.cpp
  src/actions/action_model.cpp
  src/actions/action_serializer.cpp
  src/actions/action_repository.cpp
  src/actions/action_variable_resolver.cpp
)
add_executable(textlt_action_config_importer_test
  tests/action_config_importer_test.cpp
  src/actions/action_config_importer.cpp
)
add_executable(textlt_actions_workspace_test
  tests/actions_workspace_test.cpp
  src/actions/action_model.cpp
  src/actions/action_serializer.cpp
  src/actions/action_repository.cpp
  src/actions/action_variable_resolver.cpp
  src/modals/modal_action_variables.cpp
  src/modals/action_function_builder.cpp
  src/actions/actions_workspace_component.cpp
  src/find_replace/literal_matcher.cpp
  src/actions/action_snapshot.cpp
  src/actions/actions_context_menu.cpp
  src/sidebar_component.cpp
  src/modals/modal_action_editor.cpp
  src/editor/clipboard_input.cpp
  src/modals/modal_window.cpp
  src/theme.cpp
)

add_executable(textlt_note_session_test
  tests/note_session_test.cpp
  src/notes/note_document.cpp
  src/notes/note_session.cpp
)

add_executable(textlt_notes_workspace_actions_test
  tests/notes_workspace_actions_test.cpp
  src/notes/note_document.cpp
  src/notes/note_serializer.cpp
  src/notes/note_repository.cpp
  src/notes/note_session.cpp
  src/notes/notes_context_menu.cpp
  src/notes/notes_workspace_component.cpp
  src/find_replace/literal_matcher.cpp
  src/editor/clipboard_input.cpp
  src/editor_utils.cpp
  src/theme.cpp
)

add_executable(textlt_menu_bar_notes_test
  tests/menu_bar_notes_test.cpp
  src/menu_bar.cpp
  src/theme.cpp
)

add_executable(textlt_shortcut_registry_test
  tests/shortcut_registry_test.cpp
  src/shortcut_key.cpp
  src/shortcut_registry.cpp
)

add_executable(textlt_custom_processor_builder_test
  tests/custom_processor_builder_test.cpp
  src/custom_processor_builder.cpp
  src/text_parser_manager.cpp
  src/text_parser_lua_engine.cpp
  src/builtin_text_processors.cpp
  src/text_transformer.cpp
)

add_executable(textlt_remote_path_test
  tests/remote_path_test.cpp
  src/remote/remote_connection_config.cpp
)

add_executable(textlt_remote_oauth_token_store_test
  tests/remote_oauth_token_store_test.cpp
  src/remote/remote_connection_config.cpp
  src/remote/remote_oauth_token_store.cpp
)

add_executable(textlt_remote_config_store_test
  tests/remote_config_store_test.cpp
  src/remote/remote_connection_config.cpp
  src/remote/remote_config_store.cpp
  src/remote/remote_oauth_token_store.cpp
)

add_executable(textlt_project_store_test
  tests/project_store_test.cpp
  src/project_store.cpp
)

target_include_directories(textlt_keyboard_shortcuts_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_terminal_alt_utf8_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${ftxui_SOURCE_DIR}/src
)

target_include_directories(textlt_syntax_highlighter_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_builtin_text_processors_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_app_command_registry_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_shortcut_registry_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_custom_processor_builder_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_remote_path_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_remote_oauth_token_store_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_remote_config_store_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_project_store_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

add_executable(textlt_remote_ftps_provider_test
  tests/remote_ftps_provider_test.cpp
  src/remote/remote_connection_config.cpp
  src/remote/remote_ftps_provider.cpp
  src/remote/remote_http_client.cpp
  src/remote/remote_command_runner.cpp
)

add_executable(textlt_remote_ssh_config_test
  tests/remote_ssh_config_test.cpp
  src/remote/remote_ssh_config.cpp
)

target_include_directories(textlt_remote_ssh_config_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

add_executable(textlt_remote_sftp_provider_test
  tests/remote_sftp_provider_test.cpp
  src/remote/remote_connection_config.cpp
  src/remote/remote_sftp_provider.cpp
  src/remote/remote_ssh_config.cpp
  src/remote/remote_command_runner.cpp
)

target_include_directories(textlt_remote_sftp_provider_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_remote_ftps_provider_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

add_executable(textlt_no_embedded_curl_test
  tests/no_embedded_curl_test.cpp
)

target_compile_definitions(textlt_no_embedded_curl_test PRIVATE
  TEXTLT_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
)

add_executable(textlt_remote_dropbox_provider_test
  tests/remote_dropbox_provider_test.cpp
  src/remote/remote_connection_config.cpp
  src/remote/remote_dropbox_provider.cpp
  src/remote/remote_oauth_token_store.cpp
  src/remote/remote_http_client.cpp
  src/remote/remote_command_runner.cpp
)

target_include_directories(textlt_remote_dropbox_provider_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)


add_executable(textlt_tts_pipeline_test
  tests/tts_pipeline_test.cpp
  src/cloud_tts_pipeline.cpp
  src/piper_manager.cpp
  src/remote/remote_http_client.cpp
  src/remote/remote_command_runner.cpp
)

target_include_directories(textlt_tts_pipeline_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

add_executable(textlt_piper_manager_test
  tests/piper_manager_test.cpp
  src/piper_manager.cpp
  src/remote/remote_http_client.cpp
  src/remote/remote_command_runner.cpp
)

target_include_directories(textlt_piper_manager_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

add_executable(textlt_tts_audio_player_test
  tests/tts_audio_player_test.cpp
  src/tts_audio_player.cpp
)

add_executable(textlt_ui_button_test
  tests/ui_button_test.cpp
)

add_executable(textlt_notification_manager_test
  tests/notification_manager_test.cpp
  src/notification_manager.cpp
)
add_executable(textlt_literal_matcher_test
  tests/literal_matcher_test.cpp
  src/find_replace/literal_matcher.cpp
)
target_include_directories(textlt_literal_matcher_test PRIVATE src)
target_include_directories(textlt_notification_manager_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)
add_executable(textlt_notification_overlay_test
  tests/notification_overlay_test.cpp
  src/notification_manager.cpp
  src/notification_overlay.cpp
  src/theme.cpp
)
target_include_directories(textlt_notification_overlay_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_link_libraries(textlt_notification_overlay_test PRIVATE
  ftxui::screen
  ftxui::dom
  ftxui::component
)

target_include_directories(textlt_tts_audio_player_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_ui_button_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(textlt_tts_audio_player_test PRIVATE Threads::Threads)
target_link_libraries(textlt_ui_button_test PRIVATE ftxui::component)

target_link_libraries(textlt_keyboard_shortcuts_test PRIVATE ftxui::component)
target_link_libraries(textlt_terminal_alt_utf8_test PRIVATE ftxui::component)
target_link_libraries(textlt_syntax_highlighter_test PRIVATE ftxui::dom)
target_link_libraries(textlt_shortcut_registry_test PRIVATE ftxui::component)
target_link_libraries(textlt_custom_processor_builder_test PRIVATE lua55)

target_include_directories(textlt_text_importer_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${LibArchive_INCLUDE_DIRS}
)

target_link_libraries(textlt_text_importer_test PRIVATE
  pugixml::pugixml
  ${LibArchive_LIBRARIES}
)

target_include_directories(textlt_document_navigation_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_theme_customization_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_ai_backend_utils_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_remote_command_runner_streaming_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_note_storage_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_include_directories(textlt_action_repository_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
target_include_directories(textlt_action_config_importer_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_include_directories(textlt_actions_workspace_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_note_session_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_include_directories(textlt_notes_workspace_actions_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_menu_bar_notes_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)

target_include_directories(textlt_document_paragraph_processor_test PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(textlt_document_navigation_test PRIVATE ftxui::component)
target_link_libraries(textlt_theme_customization_test PRIVATE
  ftxui::screen
  ftxui::dom
  ftxui::component
)
target_link_libraries(textlt_notes_workspace_actions_test PRIVATE
  ftxui::component
  Threads::Threads
)
target_link_libraries(textlt_actions_workspace_test PRIVATE
  ftxui::component
  Threads::Threads
  formulon_static
)
target_link_libraries(textlt_action_repository_test PRIVATE ftxui::screen formulon_static)
target_link_libraries(textlt_menu_bar_notes_test PRIVATE
  ftxui::screen
  ftxui::dom
  ftxui::component
)

target_link_libraries(textlt_ai_backend_utils_test PRIVATE Threads::Threads)
target_link_libraries(textlt_remote_command_runner_streaming_test PRIVATE Threads::Threads)
target_link_libraries(textlt_document_paragraph_processor_test PRIVATE ftxui::screen)

add_test(NAME textlt_document_navigation_test COMMAND textlt_document_navigation_test)
add_test(NAME textlt_connect_workspace_layout_test COMMAND textlt_connect_workspace_layout_test)
add_test(NAME textlt_telegram_provider_test COMMAND textlt_telegram_provider_test)
add_test(NAME textlt_editor_context_menu_test COMMAND textlt_editor_context_menu_test)
add_test(NAME textlt_open_files_bar_test COMMAND textlt_open_files_bar_test)
add_executable(textlt_git_stash_test
  tests/git_stash_test.cpp
  src/git_manager.cpp
  src/git_manager_stash.cpp
)
target_include_directories(textlt_git_stash_test PRIVATE src)
target_link_libraries(textlt_git_stash_test PRIVATE Threads::Threads)
add_test(NAME textlt_git_stash_test COMMAND textlt_git_stash_test)
if(UNIX)
  # Python is an optional test-only dependency; it is never installed or
  # included in release packages.
  find_package(Python3 QUIET COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME textlt_json_tools_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/json_tools_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_json_tools_pty_test PROPERTIES TIMEOUT 60)
    add_test(NAME textlt_find_replace_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/find_replace_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_find_replace_pty_test PROPERTIES TIMEOUT 30)
    add_test(NAME textlt_search_files_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/search_files_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_search_files_pty_test PROPERTIES TIMEOUT 30)
    add_test(NAME textlt_git_stash_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/git_stash_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_git_stash_pty_test PROPERTIES TIMEOUT 60)
    add_test(NAME textlt_open_files_bar_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/open_files_bar_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_open_files_bar_pty_test PROPERTIES TIMEOUT 60)
    add_test(NAME textlt_spreadsheet_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt>)
    add_test(NAME textlt_spreadsheet_table_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_table_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_spreadsheet_table_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_chart_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> chart)
    set_tests_properties(textlt_spreadsheet_chart_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_graphics_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> graphics)
    set_tests_properties(textlt_spreadsheet_graphics_pty_test PROPERTIES TIMEOUT 30)
    add_test(NAME textlt_spreadsheet_csv_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_csv_pty_test.py $<TARGET_FILE:textlt>)
    add_test(NAME textlt_spreadsheet_function_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_function_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_spreadsheet_function_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_recalculation_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_recalculation_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_spreadsheet_recalculation_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_axis_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_axis_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_spreadsheet_axis_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_pivot_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pivot_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_spreadsheet_pivot_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_pivot_conditions_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pivot_pty_test.py $<TARGET_FILE:textlt> conditions)
    set_tests_properties(textlt_spreadsheet_pivot_conditions_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_visuals_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> visuals)
    set_tests_properties(textlt_spreadsheet_visuals_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_sort_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> sort)
    set_tests_properties(textlt_spreadsheet_sort_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_ranges_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> ranges)
    # These end-to-end scenarios accumulate PTY waits across many interactions.
    set_tests_properties(
      textlt_spreadsheet_pty_test textlt_spreadsheet_csv_pty_test textlt_spreadsheet_ranges_pty_test
      PROPERTIES TIMEOUT 120)
    add_test(NAME textlt_spreadsheet_fill_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> fill)
    set_tests_properties(textlt_spreadsheet_fill_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_tabs_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> tabs)
    set_tests_properties(textlt_spreadsheet_tabs_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_edit_conflict_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> conflict)
    set_tests_properties(textlt_spreadsheet_edit_conflict_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_view_settings_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> view)
    set_tests_properties(textlt_spreadsheet_view_settings_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_find_rename_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> find-rename)
    set_tests_properties(textlt_spreadsheet_find_rename_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_spreadsheet_formula_copy_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/spreadsheet_pty_test.py $<TARGET_FILE:textlt> formula-copy)
    set_tests_properties(textlt_spreadsheet_formula_copy_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_project_sidebar_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/project_sidebar_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_project_sidebar_pty_test PROPERTIES TIMEOUT 30)
    add_test(NAME textlt_actions_sidebar_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/actions_sidebar_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_actions_sidebar_pty_test PROPERTIES TIMEOUT 30)
    add_test(NAME textlt_actions_variables_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/actions_variables_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_actions_variables_pty_test PROPERTIES TIMEOUT 45)
    add_test(NAME textlt_recent_files_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/recent_files_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_recent_files_pty_test PROPERTIES TIMEOUT 30)
    add_test(NAME textlt_remote_files_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/remote_files_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_remote_files_pty_test PROPERTIES TIMEOUT 60)
    add_test(NAME textlt_remote_connections_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/remote_connections_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_remote_connections_pty_test PROPERTIES TIMEOUT 60)
    set(pty_scenarios
      editing
      read_only
      compare_exit
      git_commit_paste
      terminal_clipboard
      osc52_multiline_utf8
      failed_native_write
      failed_osc52_fallback
    )
    foreach(scenario IN LISTS pty_scenarios)
      set(test_name textlt_editor_context_menu_pty_${scenario}_test)
      add_test(NAME ${test_name}
        COMMAND ${Python3_EXECUTABLE} -B
          ${CMAKE_CURRENT_SOURCE_DIR}/tests/editor_context_menu_pty_test.py
          $<TARGET_FILE:textlt> --scenario ${scenario})
    endforeach()
    set_tests_properties(
      textlt_editor_context_menu_pty_editing_test
      textlt_editor_context_menu_pty_read_only_test
      textlt_editor_context_menu_pty_git_commit_paste_test
      PROPERTIES TIMEOUT 30)
    set_tests_properties(textlt_editor_context_menu_pty_compare_exit_test
      PROPERTIES TIMEOUT 35)
    set_tests_properties(
      textlt_editor_context_menu_pty_terminal_clipboard_test
      textlt_editor_context_menu_pty_osc52_multiline_utf8_test
      PROPERTIES TIMEOUT 20)
    add_test(NAME textlt_connect_workspace_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/connect_workspace_pty_test.py
        $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_connect_workspace_pty_test PROPERTIES TIMEOUT 60)
    add_test(NAME textlt_connect_clear_history_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/connect_clear_history_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_connect_clear_history_pty_test PROPERTIES TIMEOUT 60)
    add_test(NAME textlt_irc_settings_pty_test
      COMMAND ${Python3_EXECUTABLE} -B
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/irc_settings_pty_test.py $<TARGET_FILE:textlt>)
    set_tests_properties(textlt_irc_settings_pty_test PROPERTIES TIMEOUT 60)
    set_tests_properties(textlt_editor_context_menu_pty_failed_native_write_test
      PROPERTIES TIMEOUT 15)
    set_tests_properties(textlt_editor_context_menu_pty_failed_osc52_fallback_test
      PROPERTIES TIMEOUT 20)
  endif()
endif()
add_test(NAME textlt_theme_customization_test COMMAND textlt_theme_customization_test)
add_test(NAME textlt_ai_backend_utils_test COMMAND textlt_ai_backend_utils_test)
add_test(NAME textlt_remote_command_runner_streaming_test
  COMMAND textlt_remote_command_runner_streaming_test)
add_test(NAME textlt_document_paragraph_processor_test COMMAND textlt_document_paragraph_processor_test)
add_test(NAME textlt_text_importer_test COMMAND textlt_text_importer_test)
add_test(NAME textlt_keyboard_shortcuts_test COMMAND textlt_keyboard_shortcuts_test)
add_test(NAME textlt_terminal_alt_utf8_test COMMAND textlt_terminal_alt_utf8_test)
add_test(NAME textlt_syntax_highlighter_test COMMAND textlt_syntax_highlighter_test)
add_test(NAME textlt_builtin_text_processors_test COMMAND textlt_builtin_text_processors_test)
add_test(NAME textlt_app_command_registry_test COMMAND textlt_app_command_registry_test)
add_test(NAME textlt_note_storage_test COMMAND textlt_note_storage_test)
add_test(NAME textlt_action_repository_test COMMAND textlt_action_repository_test)
add_test(NAME textlt_action_config_importer_test COMMAND textlt_action_config_importer_test)
add_test(NAME textlt_actions_workspace_test COMMAND textlt_actions_workspace_test)
add_test(NAME textlt_note_session_test COMMAND textlt_note_session_test)
add_test(NAME textlt_notes_workspace_actions_test COMMAND textlt_notes_workspace_actions_test)
add_test(NAME textlt_menu_bar_notes_test COMMAND textlt_menu_bar_notes_test)
add_test(NAME textlt_shortcut_registry_test COMMAND textlt_shortcut_registry_test)
add_test(NAME textlt_custom_processor_builder_test COMMAND textlt_custom_processor_builder_test)
add_test(NAME textlt_tts_pipeline_test COMMAND textlt_tts_pipeline_test)
add_test(NAME textlt_piper_manager_test COMMAND textlt_piper_manager_test)
add_test(NAME textlt_tts_audio_player_test COMMAND textlt_tts_audio_player_test)
add_test(NAME textlt_ui_button_test COMMAND textlt_ui_button_test)
add_test(NAME textlt_notification_manager_test COMMAND textlt_notification_manager_test)
add_test(NAME textlt_literal_matcher_test COMMAND textlt_literal_matcher_test)
add_test(NAME textlt_notification_overlay_test COMMAND textlt_notification_overlay_test)
set_tests_properties(textlt_notification_overlay_test PROPERTIES TIMEOUT 5)
add_test(NAME textlt_remote_path_test COMMAND textlt_remote_path_test)
add_test(NAME textlt_remote_oauth_token_store_test COMMAND textlt_remote_oauth_token_store_test)
add_test(NAME textlt_remote_config_store_test COMMAND textlt_remote_config_store_test)
add_test(NAME textlt_project_store_test COMMAND textlt_project_store_test)
add_test(NAME textlt_remote_ftps_provider_test COMMAND textlt_remote_ftps_provider_test)
add_test(NAME textlt_remote_ssh_config_test COMMAND textlt_remote_ssh_config_test)
add_test(NAME textlt_remote_sftp_provider_test COMMAND textlt_remote_sftp_provider_test)
add_test(NAME textlt_no_embedded_curl_test COMMAND textlt_no_embedded_curl_test)
add_test(NAME textlt_remote_dropbox_provider_test COMMAND textlt_remote_dropbox_provider_test)

add_test(NAME textlt_startup_check_test COMMAND ${CMAKE_COMMAND}
  "-Dexe=$<TARGET_FILE:textlt>"
  "-Dresources=${CMAKE_CURRENT_SOURCE_DIR}/text_processors"
  -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/startup_check.cmake")
