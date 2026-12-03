find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)

qt_add_executable(fake_copilot_bridge support/fake_copilot_bridge.cpp)
target_link_libraries(fake_copilot_bridge PRIVATE Qt6::Core dot_warnings)

set(DOT_TEST_DLL_PATH       "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/debug/bin")
set(DOT_TEST_QPA_PLUGIN_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/debug/Qt6/plugins/platforms")
set(DOT_TEST_QML_IMPORT_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/debug/Qt6/qml")
cmake_path(NATIVE_PATH DOT_TEST_DLL_PATH        DOT_TEST_DLL_PATH_NATIVE)
cmake_path(NATIVE_PATH DOT_TEST_QPA_PLUGIN_DIR  DOT_TEST_QPA_PLUGIN_DIR_NATIVE)
cmake_path(NATIVE_PATH DOT_TEST_QML_IMPORT_DIR  DOT_TEST_QML_IMPORT_DIR_NATIVE)

function(dot_add_test name)
    cmake_parse_arguments(PARSE_ARGV 1 test "" "" "TEST_ARGUMENTS")
    qt_add_executable(${name} ${test_UNPARSED_ARGUMENTS})
    target_link_libraries(${name} PRIVATE dot_lib Qt6::Test Qt6::Quick)
    # tests/support/QuickRasterizer.h is included as "support/QuickRasterizer.h".
    target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    add_test(NAME ${name} COMMAND ${name} ${test_TEST_ARGUMENTS})
    set_tests_properties(${name} PROPERTIES
        TIMEOUT 60
        LABELS "${DOT_TEST_LABEL}"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DOT_TEST_DLL_PATH_NATIVE}"
    )
endfunction()

# ctest LABELS drive the parallel CI test tiers (see .github/workflows/ci.yml).
# dot_add_test stamps each test with the current ${DOT_TEST_LABEL}; tests
# registered by raw add_test() below are
# labelled explicitly. Every test MUST carry exactly one tier label so the CI
# union guard (unit + integration + qml == `ctest -N`) holds.

# Tier 1 — unit / model (guiless)
set(DOT_TEST_LABEL unit)
dot_add_test(test_app_icon            unit/test_app_icon.cpp)
target_compile_definitions(test_app_icon PRIVATE
    DOT_APP_EXE_PATH="$<TARGET_FILE:dot>"
    DOT_ICON_PATH="${CMAKE_SOURCE_DIR}/../common/icons/dot.ico"
)
add_dependencies(test_app_icon dot)
dot_add_test(test_argv_parser         unit/test_argv_parser.cpp)
dot_add_test(test_cell_metrics        unit/test_cell_metrics.cpp)
dot_add_test(test_chat_backend        unit/test_chat_backend.cpp)
dot_add_test(test_chat_model          unit/test_chat_model.cpp)
dot_add_test(test_cmdline_model       unit/test_cmdline_model.cpp)
dot_add_test(test_config_cli_reader   unit/test_config_cli_reader.cpp)
dot_add_test(test_config_g_reader     unit/test_config_g_reader.cpp)
dot_add_test(test_config_registry     unit/test_config_registry.cpp)
add_test(NAME test_coverage_settings
    COMMAND pwsh -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/check_coverage_settings.ps1"
)
set_tests_properties(test_coverage_settings PROPERTIES LABELS "unit" TIMEOUT 60)
dot_add_test(test_cursor_blink        unit/test_cursor_blink.cpp)
dot_add_test(test_cursor_item         unit/test_cursor_item.cpp)
dot_add_test(test_grid_model          unit/test_grid_model.cpp)
dot_add_test(test_grid_runs           unit/test_grid_runs.cpp)
dot_add_test(test_hidpi_rendering     unit/test_hidpi_rendering.cpp)
dot_add_test(test_highlight_table     unit/test_highlight_table.cpp)
dot_add_test(test_image_model         unit/test_image_model.cpp)
dot_add_test(test_image_render        unit/test_image_render.cpp
    TEST_ARGUMENTS -o "${CMAKE_CURRENT_BINARY_DIR}/test_image_render.txt,txt")
dot_add_test(test_input_fuzz          unit/test_input_fuzz.cpp)
dot_add_test(test_input_handler       unit/test_input_handler.cpp)
dot_add_test(test_mode_info           unit/test_mode_info.cpp)
dot_add_test(test_mouse_input         unit/test_mouse_input.cpp)
dot_add_test(test_msgpack_rpc         unit/test_msgpack_rpc.cpp)
dot_add_test(test_option_set_dispatch unit/test_option_set_dispatch.cpp)
dot_add_test(test_resize_coalescer    unit/test_resize_coalescer.cpp)
dot_add_test(test_rounded_highlight   unit/test_rounded_highlight.cpp)
dot_add_test(test_scroll_perf_micro   unit/test_scroll_perf_micro.cpp)
dot_add_test(test_session_cache       unit/test_session_cache.cpp)
dot_add_test(test_tabpage_model       unit/test_tabpage_model.cpp)
dot_add_test(test_text_node_pool      unit/test_text_node_pool.cpp)
dot_add_test(test_ui_colors          unit/test_ui_colors.cpp
    TEST_ARGUMENTS -o "${CMAKE_CURRENT_BINARY_DIR}/test_ui_colors.txt,txt")
dot_add_test(test_version             unit/test_version.cpp)
target_compile_definitions(test_version PRIVATE DOT_EXPECTED_VERSION=${PROJECT_VERSION})

# test_app_icon constructs QGuiApplication and needs the qico imageformat
# plugin from vcpkg's debug Qt to decode :/dot.ico. The dot post-build step
# stages plugins next to dot.exe; point QT_PLUGIN_PATH at that staging dir.
set(DOT_TEST_IMAGEFORMATS_DIR "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/debug/Qt6/plugins")
cmake_path(NATIVE_PATH DOT_TEST_IMAGEFORMATS_DIR DOT_TEST_IMAGEFORMATS_DIR_NATIVE)
set_tests_properties(test_app_icon PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal;QT_QPA_PLATFORM_PLUGIN_PATH=${DOT_TEST_QPA_PLUGIN_DIR_NATIVE};QT_PLUGIN_PATH=${DOT_TEST_IMAGEFORMATS_DIR_NATIVE}"
)
# test_option_set_dispatch uses QTEST_MAIN (QGuiApplication) so it needs a
# resolvable platform plugin too.
set_tests_properties(test_option_set_dispatch PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal;QT_QPA_PLATFORM_PLUGIN_PATH=${DOT_TEST_QPA_PLUGIN_DIR_NATIVE}"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DOT_TEST_DLL_PATH_NATIVE}"
)
# test_cell_metrics uses QTEST_MAIN (QGuiApplication is needed to construct
# QFont / QFontMetricsF) and therefore also needs a resolvable platform plugin.
set_tests_properties(test_cell_metrics PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal;QT_QPA_PLATFORM_PLUGIN_PATH=${DOT_TEST_QPA_PLUGIN_DIR_NATIVE}"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DOT_TEST_DLL_PATH_NATIVE}"
)

# Tier 2 — integration (offscreen QPA, real nvim --embed)
set(DOT_TEST_LABEL integration)
dot_add_test(test_attach_and_render             integration/test_attach_and_render.cpp)
dot_add_test(test_boot_no_resize_jump           integration/test_boot_no_resize_jump.cpp)
dot_add_test(test_boot_perf                     integration/test_boot_perf.cpp)
dot_add_test(test_chat_panel                    integration/test_chat_panel.cpp)
dot_add_test(test_cmdline                       integration/test_cmdline.cpp)
dot_add_test(test_cmdline_ui                    integration/test_cmdline_ui.cpp)
target_link_libraries(test_cmdline_ui PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_config_g_globals              integration/test_config_g_globals.cpp)
dot_add_test(test_ctrl_shift_mapping            integration/test_ctrl_shift_mapping.cpp)
dot_add_test(test_cursor_motion                 integration/test_cursor_motion.cpp
    TEST_ARGUMENTS -o "${CMAKE_CURRENT_BINARY_DIR}/test_cursor_motion.txt,txt")
target_link_libraries(test_cursor_motion PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_cursor_shape                  integration/test_cursor_shape.cpp
    TEST_ARGUMENTS -o "${CMAKE_CURRENT_BINARY_DIR}/test_cursor_shape.txt,txt")
target_link_libraries(test_cursor_shape PRIVATE dot_libplugin Qt6::Quick)
qt_add_executable(test_entrypoint_driver
    support/entrypoint_driver.cpp
    "${CMAKE_SOURCE_DIR}/src/main.cpp"
)
target_compile_definitions(test_entrypoint_driver PRIVATE main=dotTestMain)
target_link_libraries(test_entrypoint_driver PRIVATE dot_lib dot_libplugin Qt6::Quick)
add_dependencies(test_entrypoint_driver dot)
add_test(NAME test_entrypoint_smoke
    COMMAND pwsh -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/entrypoint_smoke.ps1"
        -DriverPath "$<TARGET_FILE:test_entrypoint_driver>"
        -ExePath "$<TARGET_FILE:dot>"
)
set_tests_properties(test_entrypoint_smoke PROPERTIES LABELS "integration" TIMEOUT 90)
set_tests_properties(test_entrypoint_smoke test_session_cache PROPERTIES RESOURCE_LOCK "session_cache")
dot_add_test(test_image_api                     integration/test_image_api.cpp)
target_link_libraries(test_image_api PRIVATE dot_libplugin Qt6::Quick)
set_tests_properties(test_image_api PROPERTIES TIMEOUT 120)
dot_add_test(test_insert_and_quit               integration/test_insert_and_quit.cpp)
dot_add_test(test_open_file_arg                 integration/test_open_file_arg.cpp)
dot_add_test(test_pixel_snapshot                integration/test_pixel_snapshot.cpp)
dot_add_test(test_resize                        integration/test_resize.cpp)
dot_add_test(test_resize_smoothness             integration/test_resize_smoothness.cpp)
dot_add_test(test_restart                       integration/test_restart.cpp)
dot_add_test(test_restart_resize_fit            integration/test_restart_resize_fit.cpp)
dot_add_test(test_runtime_set_options           integration/test_runtime_set_options.cpp)
dot_add_test(test_scroll_perf                   integration/test_scroll_perf.cpp)
target_link_libraries(test_scroll_perf PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_startup_activation            integration/test_startup_activation.cpp)
target_link_libraries(test_startup_activation PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_startup_failure_product       integration/test_startup_failure_product.cpp)
target_compile_definitions(test_startup_failure_product PRIVATE
    DOT_APP_EXE_PATH="$<TARGET_FILE:dot>"
)
target_link_libraries(test_startup_failure_product PRIVATE Gdi32 Ole32 Uiautomationcore User32)
add_dependencies(test_startup_failure_product dot)
set_tests_properties(test_startup_failure_product PROPERTIES TIMEOUT 120)
dot_add_test(test_tabline                       integration/test_tabline.cpp)
target_link_libraries(test_tabline PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_title_updates                 integration/test_title_updates.cpp)
dot_add_test(test_ui_color_bindings             integration/test_ui_color_bindings.cpp
    TEST_ARGUMENTS -o "${CMAKE_CURRENT_BINARY_DIR}/test_ui_color_bindings.txt,txt")
target_link_libraries(test_ui_color_bindings PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_visual_on_drag                integration/test_visual_on_drag.cpp
    TEST_ARGUMENTS -o "${CMAKE_CURRENT_BINARY_DIR}/test_visual_on_drag.txt,txt")
target_link_libraries(test_visual_on_drag PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_wheel_scroll                  integration/test_wheel_scroll.cpp)
target_link_libraries(test_wheel_scroll PRIVATE dot_libplugin Qt6::Quick)
dot_add_test(test_window_snap                   integration/test_window_snap.cpp)
target_link_libraries(test_window_snap PRIVATE dot_libplugin Qt6::GuiPrivate Qt6::Quick)

# test_runtime_set_options loads Main.qml under one of its cases.
target_link_libraries(test_runtime_set_options PRIVATE dot_libplugin Qt6::GuiPrivate Qt6::Quick)

# User-POV smoke harness loads Main.qml in a real QQuickWindow and drives it
# via QTest::keyClick — exercises the full focus chain, not just the connector.
# Needs dot_libplugin (registers the Dot QML module) + Qt6::Quick (QQuickWindow).
dot_add_test(test_user_smoke        integration/test_user_smoke.cpp)
target_link_libraries(test_user_smoke PRIVATE dot_libplugin Qt6::Quick)

# Chat panel end-to-end also loads Main.qml and drives the focus chain via
# mouse/key clicks — same QML registration link requirement.
target_link_libraries(test_chat_panel PRIVATE dot_libplugin Qt6::GuiPrivate Qt6::Quick)
foreach(t test_chat_backend test_chat_panel)
    add_dependencies(${t} fake_copilot_bridge)
    target_compile_definitions(${t} PRIVATE DOT_FAKE_BRIDGE_PATH="$<TARGET_FILE:fake_copilot_bridge>")
endforeach()

# Float-click tests also load Main.qml in a real QQuickWindow and inject mouse
# events through Qt's hit-test, so they need the same QML registration link.
target_link_libraries(test_boot_no_resize_jump PRIVATE dot_libplugin Qt6::Quick)
target_link_libraries(test_boot_perf           PRIVATE dot_libplugin Qt6::Quick)

# Instantiates GridItem (a QQuickItem) to exercise GridItem::maybeResizeUi.
target_link_libraries(test_restart_resize_fit  PRIVATE dot_libplugin Qt6::Quick)

foreach(t test_attach_and_render test_boot_no_resize_jump test_boot_perf test_chat_panel test_cmdline test_cmdline_ui test_config_g_globals test_ctrl_shift_mapping test_cursor_motion test_cursor_shape test_image_api test_insert_and_quit test_open_file_arg test_resize test_resize_smoothness test_restart test_restart_resize_fit test_runtime_set_options test_scroll_perf test_startup_activation test_startup_failure_product test_tabline test_title_updates test_ui_color_bindings test_user_smoke test_visual_on_drag test_wheel_scroll test_window_snap)
    set_tests_properties(${t} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=minimal;QT_QPA_PLATFORM_PLUGIN_PATH=${DOT_TEST_QPA_PLUGIN_DIR_NATIVE};QML_IMPORT_PATH=${DOT_TEST_QML_IMPORT_DIR_NATIVE};QML2_IMPORT_PATH=${DOT_TEST_QML_IMPORT_DIR_NATIVE};QT_SCALE_FACTOR=1;QT_AUTO_SCREEN_SCALE_FACTOR=0"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DOT_TEST_DLL_PATH_NATIVE}"
    )
endforeach()

# test_restart spawns a SECOND nvim (the :restart handoff) on top of the first,
# so it needs headroom above the default 60s ceiling under parallel load.
set_tests_properties(test_restart PROPERTIES TIMEOUT 120)
# test_cmdline, test_cmdline_ui and test_tabline also run a :restart handoff.
set_tests_properties(test_cmdline test_cmdline_ui test_tabline PROPERTIES TIMEOUT 120)


# Perf tests assert hard wall-clock ceilings (test_boot_perf: boot < 3000ms;
# test_scroll_perf_micro: scroll median < 500us; test_scroll_perf: 100 j-presses
# < 3000ms). Under `ctest --parallel` they must not share the CPU with other
# tests or the timing goes noisy and they flake. RUN_SERIAL makes ctest schedule
# each one alone even inside a parallel run — they still execute and still catch
# regressions, just never concurrently. DOT_SKIP_PERF=1 remains the escape hatch
# for genuinely slow machines.
set_tests_properties(test_boot_perf test_scroll_perf test_scroll_perf_micro PROPERTIES
    RUN_SERIAL TRUE
)


# Pixel-snapshot test needs to find tests/golden/ relative to the source tree.
# It is deliberately NOT in the minimal-QPA list above: it drives no nvim, and
# the minimal platform has an empty font database and cannot grab a window, so
# under it the "snapshot" would be a blank image that no font regression could
# ever disturb.
set_tests_properties(test_pixel_snapshot PROPERTIES
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
)

# Tier 3 — QML tests (qmltest)
qt_add_executable(test_qml qml/main_qmltest.cpp)
target_link_libraries(test_qml PRIVATE dot_lib dot_libplugin Qt6::QuickTest Qt6::Qml)
add_test(NAME test_qml
    COMMAND test_qml -input ${CMAKE_CURRENT_SOURCE_DIR}/qml
)
set_tests_properties(test_qml PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=minimal;QT_QPA_PLATFORM_PLUGIN_PATH=${DOT_TEST_QPA_PLUGIN_DIR_NATIVE};QML_IMPORT_PATH=${DOT_TEST_QML_IMPORT_DIR_NATIVE};QML2_IMPORT_PATH=${DOT_TEST_QML_IMPORT_DIR_NATIVE}"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DOT_TEST_DLL_PATH_NATIVE}"
    LABELS "qml"
    TIMEOUT 30
)

get_test_property(test_qml ENVIRONMENT qml_test_environment)
get_test_property(test_qml ENVIRONMENT_MODIFICATION qml_test_path)
set_tests_properties(test_qml PROPERTIES ENVIRONMENT "${qml_test_environment};QT_SCALE_FACTOR=1")
foreach(scale IN ITEMS 1.5 2)
    string(REPLACE "." "_" scale_suffix "${scale}")
    add_test(NAME test_qml_scale_${scale_suffix}
        COMMAND test_qml -input ${CMAKE_CURRENT_SOURCE_DIR}/qml
    )
    set_tests_properties(test_qml_scale_${scale_suffix} PROPERTIES
        ENVIRONMENT "${qml_test_environment};QT_SCALE_FACTOR=${scale}"
        ENVIRONMENT_MODIFICATION "${qml_test_path}"
        LABELS "qml"
        TIMEOUT 30
    )
endforeach()

# Pixel-probe tests address the rendered image in logical coordinates and, for
# test_pixel_snapshot, compare it against a golden stored at 1:1. Disable Qt's
# high-DPI scaling so one logical pixel is one device pixel regardless of the
# host's display scale; without this the golden is not portable between
# machines. QuickRasterizer::isUnscaled() makes a missing setting a hard fail.
set_tests_properties(
    test_hidpi_rendering
    test_pixel_snapshot
    test_rounded_highlight
    test_text_node_pool
    PROPERTIES ENVIRONMENT "QT_ENABLE_HIGHDPI_SCALING=0;QT_SCALE_FACTOR=1;QT_AUTO_SCREEN_SCALE_FACTOR=0"
)

set_tests_properties(test_image_render PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_ENABLE_HIGHDPI_SCALING=0;QT_SCALE_FACTOR=1;QT_AUTO_SCREEN_SCALE_FACTOR=0"
)
foreach(scale IN ITEMS 1.5 2)
    string(REPLACE "." "_" scale_suffix "${scale}")
    add_test(NAME test_image_render_scale_${scale_suffix}
        COMMAND test_image_render -o
            "${CMAKE_CURRENT_BINARY_DIR}/test_image_render_scale_${scale_suffix}.txt,txt"
    )
    set_tests_properties(test_image_render_scale_${scale_suffix} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_ENABLE_HIGHDPI_SCALING=0;QT_SCALE_FACTOR=${scale};QT_AUTO_SCREEN_SCALE_FACTOR=0"
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${DOT_TEST_DLL_PATH_NATIVE}"
        LABELS "unit"
        TIMEOUT 60
    )
endforeach()

if(WIN32)
    add_test(NAME test_bridge_staged
        COMMAND pwsh -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_CURRENT_SOURCE_DIR}/check_bridge_staged.ps1"
            -DeployDir "$<TARGET_FILE_DIR:dot>"
    )
    set_tests_properties(test_bridge_staged PROPERTIES LABELS "unit" TIMEOUT 60)
endif()

# Deploy-integrity check — deterministic (no launch). Guards the EXPLICIT, hand-picked Qt
# deploy list in the top-level CMakeLists.txt against two independent, derived expectations:
#   (A) every Qt6*.dll imported by dot.exe or a deployed plugin is itself deployed, and
#   (B) every `import Qt...` in qml/ has its module directory + backing plugin deployed.
# Every other test loads Qt from the full vcpkg tree on PATH and so cannot catch a deploy
# omission; this one reads the deployed binaries + qml source directly, so it is not flaky.
# It inspects the real product exe, so it depends on the dot target (and its POST_BUILD
# deploy) being built.
add_test(NAME test_deploy_manifest
    COMMAND pwsh -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/check_deploy.ps1"
        -DeployDir "$<TARGET_FILE_DIR:dot>"
        -QmlSourceDir "${CMAKE_SOURCE_DIR}/qml"
)
set_tests_properties(test_deploy_manifest PROPERTIES TIMEOUT 60 LABELS "unit")

# End-to-end version gates — exercise the real product exe (not a test double), so they
# depend on the dot target + its POST_BUILD deploy. test_cli_version proves the wired
# binary prints the canonical version on `--version`; test_version_metadata proves the
# Windows VERSIONINFO metadata equals PROJECT_VERSION exactly.
add_test(NAME test_cli_version COMMAND dot --version)
set_tests_properties(test_cli_version PROPERTIES
    TIMEOUT 60
    LABELS "unit"
    PASS_REGULAR_EXPRESSION "^dot ${PROJECT_VERSION}"
)

add_test(NAME test_version_metadata
    COMMAND pwsh -NoProfile -ExecutionPolicy Bypass
        -File "${CMAKE_CURRENT_SOURCE_DIR}/version_metadata_check.ps1"
        -ExePath "$<TARGET_FILE:dot>"
        -ExpectedVersion "${PROJECT_VERSION}"
)
set_tests_properties(test_version_metadata PROPERTIES TIMEOUT 60 LABELS "unit")
