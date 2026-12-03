cmake_minimum_required(VERSION 4.2)
find_program(DOT_CARGO cargo)
if(NOT DOT_CARGO)
    message(FATAL_ERROR "cargo was not found on PATH. Install rustup (SETUP.md section 10), then reconfigure.")
endif()
project(dot LANGUAGES CXX VERSION 1.11.0)

# vcpkg reads vcpkg.json's version before CMake runs, so it is a second persisted copy
# of the canonical project() version rather than a generated one.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg.json" DOT_VCPKG_JSON)
string(JSON DOT_VCPKG_VERSION GET "${DOT_VCPKG_JSON}" version)
if(NOT "${DOT_VCPKG_VERSION}" STREQUAL "${PROJECT_VERSION}")
    message(FATAL_ERROR
        "Version mismatch: vcpkg.json version '${DOT_VCPKG_VERSION}' != project() VERSION "
        "'${PROJECT_VERSION}'. Keep CMakeLists.txt and vcpkg.json in sync.")
endif()

# Generate the single source of truth for the C++ version and the Windows exe metadata
# from PROJECT_VERSION, into the binary tree.
configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/include/Version.h.in"
    "${CMAKE_BINARY_DIR}/generated/Version.h" @ONLY)
if(WIN32)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/dot_version.rc.in"
        "${CMAKE_BINARY_DIR}/generated/dot_version.rc" @ONLY)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

option(DOT_ENABLE_ASAN "Build with MSVC AddressSanitizer" OFF)
option(DOT_WERROR "Treat dot's own compiler warnings as errors (CI gate)" OFF)
option(BUILD_TESTING "Build the test suites" ON)

find_package(Qt6 6.10 REQUIRED COMPONENTS Core Gui Network Qml Quick QuickTest Test)
find_package(msgpack-cxx CONFIG REQUIRED)

qt_standard_project_setup(REQUIRES 6.10)

if(MSVC)
    # Treat angle-bracket includes as external (system) headers and suppress
    # their warnings. Keeps /W4 strict for our own code while letting Qt's
    # qnumeric.h / qvariant.h / qjsengine.h C4702 unreachable-code warnings
    # through without polluting our build.
    add_compile_options(/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /utf-8
                        /external:anglebrackets /external:W0)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
    if(DOT_ENABLE_ASAN)
        add_compile_options(/fsanitize=address)
    endif()
endif()

# Warnings-as-errors, scoped to dot's OWN targets only — never Qt/vcpkg/msgpack.
# A global /WX breaks on Qt headers' C4702 unreachable-code warnings even with
# /external:anglebrackets /external:W0, so it can't live in the add_compile_options
# above. Instead this interface carrier applies /WX per target and is opted in by
# CI with -DDOT_WERROR=ON. Link it PRIVATE into each first-party target.
add_library(dot_warnings INTERFACE)
if(MSVC)
    # /WX promotes ALL warnings to errors, including C4702 (unreachable code)
    # emitted from Qt's <QtCore/qnumeric.h> during code generation. That warning
    # is NOT suppressed by /external:anglebrackets /external:W0 (a known MSVC
    # limitation: codegen-phase diagnostics ignore /external), so it would break
    # a /WX build even though it originates entirely in Qt. Disable just C4702
    # under WERROR; every other warning in dot's own code is still an error.
    target_compile_options(dot_warnings INTERFACE
        $<$<BOOL:${DOT_WERROR}>:/WX;/wd4702>)
endif()

set(DOT_LIB_SOURCES
    src/AppIcon.cpp             include/AppIcon.h
    src/ArgvParser.cpp          include/ArgvParser.h
    src/BridgeProtocol.cpp      include/BridgeProtocol.h
    src/CellMetrics.cpp         include/CellMetrics.h
    src/ChatBackend.cpp         include/ChatBackend.h
    src/ChatModel.cpp           include/ChatModel.h
    src/CmdlineModel.cpp        include/CmdlineModel.h
    src/ColorPalette.cpp        include/ColorPalette.h
    src/Config.cpp              include/Config.h
    src/ConfigCliReader.cpp     include/ConfigCliReader.h
    src/ConfigGGlobalReader.cpp include/ConfigGGlobalReader.h
    src/CursorBlink.cpp         include/CursorBlink.h
    src/CursorBlinkState.cpp    include/CursorBlinkState.h
    src/CursorItem.cpp          include/CursorItem.h
    src/GridItem.cpp            include/GridItem.h
    src/GridModel.cpp           include/GridModel.h
    src/GridRuns.cpp            include/GridRuns.h
    src/HighlightTable.cpp      include/HighlightTable.h
    src/ImageItem.cpp           include/ImageItem.h
    src/ImageModel.cpp          include/ImageModel.h
    src/InputHandler.cpp        include/InputHandler.h
    src/ModeInfo.cpp            include/ModeInfo.h
    src/MsgpackRpc.cpp          include/MsgpackRpc.h
    src/NvimConnector.cpp       include/NvimConnector.h
    src/RectNodePool.cpp        include/RectNodePool.h
    src/ResizeCoalescer.cpp     include/ResizeCoalescer.h
    src/SessionCache.cpp        include/SessionCache.h
    src/TabpageModel.cpp        include/TabpageModel.h
    src/TextNodePool.cpp        include/TextNodePool.h
    src/VersionString.cpp       include/VersionString.h
    src/WindowChrome.cpp        include/WindowChrome.h
)

qt_add_library(dot_lib STATIC ${DOT_LIB_SOURCES} resources/dot.qrc)
target_include_directories(dot_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR}/generated)
target_link_libraries(dot_lib
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Qt6::Qml
        Qt6::Quick
        msgpack-cxx
)
target_link_libraries(dot_lib PRIVATE $<$<PLATFORM_ID:Windows>:dwmapi>)
target_link_libraries(dot_lib PRIVATE dot_warnings)
set_target_properties(dot_lib PROPERTIES AUTOMOC ON)

qt_add_qml_module(dot_lib
    URI Dot
    VERSION 1.0
    QML_FILES
        qml/ChatPanel.qml
        qml/CommandPanel.qml
        qml/DesktopMetrics.qml
        qml/Main.qml
        qml/NeutralButton.qml
        qml/NeutralChip.qml
        qml/NeutralControl.qml
        qml/Shell.qml
)

if(WIN32)
    set_property(SOURCE resources/dot.rc APPEND PROPERTY
        OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../common/icons/dot.ico")
    qt_add_executable(dot src/main.cpp resources/dot.rc "${CMAKE_BINARY_DIR}/generated/dot_version.rc")
else()
    qt_add_executable(dot src/main.cpp)
endif()
target_link_libraries(dot PRIVATE dot_lib dot_libplugin)
target_link_libraries(dot PRIVATE dot_warnings)
set_target_properties(dot PROPERTIES WIN32_EXECUTABLE TRUE)

if(WIN32)
    # vcpkg's Qt install splits debug/release across separate prefixes, and
    # windeployqt can't be redirected to the debug prefix. We deploy the
    # minimum runtime ourselves: Qt DLLs, the platform plugin, and the QML
    # modules our QML files actually import.
    if(CMAKE_BUILD_TYPE STREQUAL "Debug")
        set(DOT_VCPKG_PREFIX "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/debug")
        set(DOT_QT_DLL_SUFFIX "d")
    else()
        set(DOT_VCPKG_PREFIX "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}")
        set(DOT_QT_DLL_SUFFIX "")
    endif()
    set(DOT_QT_BIN     "${DOT_VCPKG_PREFIX}/bin")
    set(DOT_QT_PLUGINS "${DOT_VCPKG_PREFIX}/Qt6/plugins")
    set(DOT_QT_QML     "${DOT_VCPKG_PREFIX}/Qt6/qml")
    set(DOT_OUT_DIR    "$<TARGET_FILE_DIR:dot>")

    set(DOT_COPILOT_BRIDGE_TARGET x86_64-pc-windows-msvc)
    set(DOT_COPILOT_BRIDGE_EXE
        "${CMAKE_BINARY_DIR}/copilot_bridge/${DOT_COPILOT_BRIDGE_TARGET}/release/dot_copilot_bridge.exe")
    add_custom_target(dot_copilot_bridge
        COMMAND "${DOT_CARGO}" build --locked --release --target "${DOT_COPILOT_BRIDGE_TARGET}"
            --target-dir "${CMAKE_BINARY_DIR}/copilot_bridge"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${DOT_OUT_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${DOT_COPILOT_BRIDGE_EXE}" "${DOT_OUT_DIR}/"
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/copilot_bridge"
        VERBATIM
    )
    add_dependencies(dot dot_copilot_bridge)

    # qt.conf tells Qt to look in the local dir for plugins + QML modules.
    file(WRITE "${CMAKE_BINARY_DIR}/qt.conf"
"[Paths]
Plugins = .
Qml2Imports = .
")

    # Explicit list of the Qt6 runtime DLLs dot actually loads (measured from
    # Process.Modules on a real launch). This replaces a blanket
    # `file(GLOB Qt6*.dll)` that copied EVERY Qt6 module — Qt6Widgets,
    # Qt6PrintSupport, Qt6ShaderTools, every QuickControls2 style — none of which
    # dot loads. Those unused files still cost cold-start time: Qt's plugin/QML
    # discovery stats+reads them and Windows Defender scans each on first sight.
    # VCPKG_APPLOCAL_DEPS continues to supply the non-Qt transitive deps
    # (freetype/harfbuzz/icu/pcre2/zlib/brotli/...), which windeployqt does NOT.
    #
    # GUARDED BY tests/check_deploy.ps1 (ctest: test_deploy_manifest). If you add a
    # Qt module or a QML import and forget to deploy it here, that test fails with a
    # FIX hint pointing back at this block — you never edit the test, only this list.
    set(DOT_QT_RUNTIME_DLLS
        Qt6Core
        Qt6Gui
        Qt6Network
        Qt6Qml
        Qt6QmlMeta
        Qt6QmlModels
        Qt6QmlWorkerScript
        Qt6Quick
    )
    set(DOT_QT_DLL_PATHS "")
    foreach(_qtdll ${DOT_QT_RUNTIME_DLLS})
        list(APPEND DOT_QT_DLL_PATHS
            "${DOT_QT_BIN}/${_qtdll}${DOT_QT_DLL_SUFFIX}.dll")
    endforeach()

    add_custom_command(TARGET dot POST_BUILD
        # qt.conf next to dot.exe so plugin/QML lookup is self-contained
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_BINARY_DIR}/qt.conf"
            "${DOT_OUT_DIR}/qt.conf"
        # Only the Qt6 modules dot loads (not the whole Qt6*.dll set)
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            ${DOT_QT_DLL_PATHS}
            "${DOT_OUT_DIR}/"
        # Platform plugin (always required)
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DOT_OUT_DIR}/platforms"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DOT_QT_PLUGINS}/platforms/qwindows${DOT_QT_DLL_SUFFIX}.dll"
            "${DOT_OUT_DIR}/platforms/qwindows${DOT_QT_DLL_SUFFIX}.dll"
        # Minimal platform (for tests under QT_QPA_PLATFORM=minimal)
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DOT_QT_PLUGINS}/platforms/qminimal${DOT_QT_DLL_SUFFIX}.dll"
            "${DOT_OUT_DIR}/platforms/qminimal${DOT_QT_DLL_SUFFIX}.dll"
        # ICO image format plugin (needed to load :/dot.ico for window icon)
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DOT_OUT_DIR}/imageformats"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DOT_QT_PLUGINS}/imageformats/qico${DOT_QT_DLL_SUFFIX}.dll"
            "${DOT_OUT_DIR}/imageformats/qico${DOT_QT_DLL_SUFFIX}.dll"
        # QML modules — ONLY what dot imports (QtQuick + QtQuick.Window) plus the
        # QtQml core they depend on. Previously the whole QtQuick tree (~70MB with
        # Controls/Dialogs/Particles/Effects/Shapes/NativeStyle + PDBs) was copied
        # wholesale — the dominant cold-start payload source.
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DOT_OUT_DIR}/QtQuick"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DOT_QT_QML}/QtQuick/qmldir"
            "${DOT_QT_QML}/QtQuick/plugins.qmltypes"
            "${DOT_QT_QML}/QtQuick/qtquick2plugin${DOT_QT_DLL_SUFFIX}.dll"
            "${DOT_OUT_DIR}/QtQuick/"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${DOT_QT_QML}/QtQuick/Window"   "${DOT_OUT_DIR}/QtQuick/Window"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${DOT_OUT_DIR}/QtQml"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${DOT_QT_QML}/QtQml/qmldir"
            "${DOT_QT_QML}/QtQml/plugins.qmltypes"
            "${DOT_QT_QML}/QtQml/qmlplugin${DOT_QT_DLL_SUFFIX}.dll"
            "${DOT_OUT_DIR}/QtQml/"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${DOT_QT_QML}/QtQml/Models"        "${DOT_OUT_DIR}/QtQml/Models"
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${DOT_QT_QML}/QtQml/WorkerScript"  "${DOT_OUT_DIR}/QtQml/WorkerScript"
        # QtTest QML module — tier-3 qmltest needs it; harmless for the app.
        COMMAND ${CMAKE_COMMAND} -E copy_directory_if_different
            "${DOT_QT_QML}/QtTest"           "${DOT_OUT_DIR}/QtTest"
        COMMENT "Deploying trimmed Qt runtime (loaded DLLs + imported QML modules) next to dot.exe"
        VERBATIM
    )

    # QtQuick.Window's qmldir declares a REQUIRED (non-optional) `plugin
    # quickwindowplugin`, but Qt's debug build ships the DLL suffixed
    # (quickwindowplugind.dll) while the config-agnostic qmldir keeps the base
    # name. tests/check_deploy.ps1 resolves that declared name literally, so a
    # debug deploy looks for quickwindowplugin.dll and fails. Deploy an unsuffixed
    # copy of the debug plugin so the declared name resolves — it is a valid debug
    # binary, and Qt still prefers the suffixed variant at runtime. Release already
    # ships quickwindowplugin.dll, so this is debug-only (DOT_QT_DLL_SUFFIX set).
    if(DOT_QT_DLL_SUFFIX)
        add_custom_command(TARGET dot POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${DOT_QT_QML}/QtQuick/Window/quickwindowplugin${DOT_QT_DLL_SUFFIX}.dll"
                "${DOT_OUT_DIR}/QtQuick/Window/quickwindowplugin.dll"
            COMMENT "Deploying unsuffixed QtQuick.Window plugin alias for the debug deploy-manifest check"
            VERBATIM
        )
    endif()
endif()

if(BUILD_TESTING)
    enable_testing()
    add_subdirectory(tests)
endif()

install(TARGETS dot
    RUNTIME DESTINATION bin
    BUNDLE DESTINATION .
)
if(WIN32)
    install(PROGRAMS "${DOT_COPILOT_BRIDGE_EXE}" DESTINATION bin)
endif()

if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug" AND WIN32)
    include(InstallRequiredSystemLibraries)
    if(MSVC AND NOT CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
        message(FATAL_ERROR "The MSVC redistributable runtime is required for portable deployment.")
    endif()

    qt_generate_deploy_app_script(
        TARGET dot
        OUTPUT_SCRIPT deploy_script
        NO_COMPILER_RUNTIME
        NO_TRANSLATIONS
        NO_UNSUPPORTED_PLATFORM_ERROR
        DEPLOY_TOOL_OPTIONS
            --no-libraries
            --no-system-d3d-compiler
            --no-system-dxc-compiler
            --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
            --skip-plugin-types qmltooling
    )
    install(SCRIPT ${deploy_script})

    if(MSVC)
        get_filename_component(DOT_COMPILER_DIRECTORY "${CMAKE_CXX_COMPILER}" DIRECTORY)
        find_program(DOT_DUMPBIN dumpbin HINTS "${DOT_COMPILER_DIRECTORY}" REQUIRED)
        install(CODE "set(CMAKE_GET_RUNTIME_DEPENDENCIES_COMMAND \"${DOT_DUMPBIN}\")")
    endif()

    # Qt's Windows deployment tool does not copy vcpkg's non-Qt dependencies.
    install(CODE [=[
        if(POLICY CMP0207)
            cmake_policy(SET CMP0207 NEW)
        endif()
        file(GLOB_RECURSE runtime_modules
            "${CMAKE_INSTALL_PREFIX}/Qt6/plugins/*.dll"
            "${CMAKE_INSTALL_PREFIX}/Qt6/qml/*.dll"
        )
        file(GET_RUNTIME_DEPENDENCIES
            EXECUTABLES
                "${CMAKE_INSTALL_PREFIX}/bin/dot.exe"
                "${CMAKE_INSTALL_PREFIX}/bin/dot_copilot_bridge.exe"
            MODULES ${runtime_modules}
            DIRECTORIES
                "${CMAKE_INSTALL_PREFIX}/bin"
                "$<TARGET_FILE_DIR:Qt6::Core>"
            PRE_EXCLUDE_REGEXES "api-ms-.*" "ext-ms-.*"
            POST_EXCLUDE_REGEXES
                [[.*[/\\][Ss][Yy][Ss][Tt][Ee][Mm]32[/\\].*]]
                [[.*[/\\][Ss][Yy][Ss][Ww][Oo][Ww]64[/\\].*]]
                [[.*[/\\][Ww][Ii][Nn][Ss][Xx][Ss][/\\].*]]
            RESOLVED_DEPENDENCIES_VAR runtime_dependencies
            UNRESOLVED_DEPENDENCIES_VAR unresolved_dependencies
            CONFLICTING_DEPENDENCIES_PREFIX conflicting_dependencies
        )
        if(unresolved_dependencies)
            message(FATAL_ERROR "Unresolved runtime dependencies: ${unresolved_dependencies}")
        endif()
        if(conflicting_dependencies_FILENAMES)
            message(FATAL_ERROR "Conflicting runtime dependencies: ${conflicting_dependencies_FILENAMES}")
        endif()
        foreach(dependency IN LISTS runtime_dependencies)
            file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/bin" TYPE SHARED_LIBRARY FILES "${dependency}")
        endforeach()
    ]=])
endif()
