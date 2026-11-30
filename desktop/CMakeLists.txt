cmake_minimum_required(VERSION 3.25)
project(bacuri-vms-client LANGUAGES CXX)

# Bacuri VMS desktop workstation. Each module is a library with its own
# directory under src and depends only on the modules listed for it. See ADR-023.

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_compile_options(-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion)

include(CTest)
find_package(Qt6 6.8 REQUIRED COMPONENTS WebSockets Concurrent DBus Gui Network OpenGL Qml Quick QuickControls2)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GST REQUIRED IMPORTED_TARGET gstreamer-1.0>=1.26 gstreamer-app-1.0 gstreamer-video-1.0 gstreamer-gl-1.0 gstreamer-webrtc-1.0 gstreamer-sdp-1.0)
pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
find_package(nlohmann_json 3.11.3 QUIET CONFIG)
if(NOT TARGET nlohmann_json::nlohmann_json)
    find_path(bacuri_json_headers nlohmann/json.hpp HINTS /opt/bacuri/desktop-sdk/include REQUIRED)
    add_library(nlohmann_json::nlohmann_json INTERFACE IMPORTED)
    target_include_directories(nlohmann_json::nlohmann_json SYSTEM INTERFACE "${bacuri_json_headers}")
endif()
include(../src/archive/verify_targets.cmake)
find_package(QMapLibre 3.0 REQUIRED COMPONENTS Core)
qt_standard_project_setup(REQUIRES 6.8)

# Diagnostics: measurement of frame times and frame paths, without Qt or GStreamer.
add_library(bacuri-vms-client-diagnostics STATIC src/diagnostics/frame_stats.cpp)
target_include_directories(bacuri-vms-client-diagnostics PUBLIC src)

# Site: sign-in through the system browser, the desktop session and the gateway for resources of the site.
add_library(bacuri-vms-client-site STATIC src/site/help.cpp src/site/pkce.cpp src/site/sign_in.cpp src/site/site_proxy.cpp src/site/site_access.cpp)
set_target_properties(bacuri-vms-client-site PROPERTIES AUTOMOC ON)
qt_extract_metatypes(bacuri-vms-client-site)
target_include_directories(bacuri-vms-client-site PUBLIC src PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../src")
target_link_libraries(bacuri-vms-client-site PUBLIC Qt6::Core Qt6::Gui Qt6::Network)

# Media: video streams from the decoder into Qt Quick on a common timeline, the choice of the hardware
# decoder, the software mode of a station without a GPU and the fallback to software decoding.
add_library(bacuri-vms-client-media STATIC
    src/media/native_frame.cpp src/media/wall_texture.cpp src/media/graphics_probe.cpp src/media/stream_group.cpp src/media/video_stream.cpp)
set_target_properties(bacuri-vms-client-media PROPERTIES AUTOMOC ON)
target_include_directories(bacuri-vms-client-media PUBLIC src)
target_link_libraries(bacuri-vms-client-media
    PUBLIC Qt6::Core Qt6::Gui Qt6::Quick PkgConfig::GST
    PRIVATE bacuri-vms-client-diagnostics)

# Map: the MapLibre map as a Qt Quick item, published as the QML module Bacuri.Vms.Client.Map.
qt_add_library(bacuri-vms-client-map STATIC)
qt_add_qml_module(bacuri-vms-client-map
    URI Bacuri.Vms.Client.Map
    VERSION 1.0
    SOURCES src/map/map_view.cpp src/map/map_view.hpp
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/qml/Bacuri/Vms/Client/Map
    NO_IMPORT_SCAN
)
# The QML type registration includes the headers of the module by their file names.
target_include_directories(bacuri-vms-client-map PUBLIC src PRIVATE src/map)
target_link_libraries(bacuri-vms-client-map PUBLIC Qt6::OpenGL Qt6::Quick QMapLibre::Core)

# Video and map bench: measures the media and map paths on a station.
qt_add_executable(bacuri-vms-client-bench tools/bench/main.cpp)
qt_add_qml_module(bacuri-vms-client-bench
    URI Bacuri.Vms.Client.Bench
    VERSION 1.0
    QML_FILES tools/bench/Bench.qml
    NO_RESOURCE_TARGET_PATH
    NO_IMPORT_SCAN
)
target_link_libraries(bacuri-vms-client-bench PRIVATE
    bacuri-vms-client-diagnostics bacuri-vms-client-site bacuri-vms-client-media bacuri-vms-client-mapplugin
    Qt6::Gui Qt6::Qml Qt6::Quick)

# Sign-in check: signs in through the browser, reads the session and signs out.
qt_add_executable(bacuri-vms-client-signin tools/signin/main.cpp)
target_link_libraries(bacuri-vms-client-signin PRIVATE bacuri-vms-client-site)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(messages ${CMAKE_CURRENT_BINARY_DIR}/messages.json)
set(root ${PROJECT_SOURCE_DIR}/..)
add_custom_command(OUTPUT ${messages}
    COMMAND ${Python3_EXECUTABLE} ${root}/tools/errors.py json
        ${CMAKE_CURRENT_BINARY_DIR}/retry.json ${CMAKE_CURRENT_BINARY_DIR}/codes.json ${messages}
    DEPENDS ${root}/tools/errors.py ${root}/contracts/v1/errors.yaml
        ${root}/web/client/src/i18n/en.ts ${root}/web/client/src/i18n/ru.ts VERBATIM)
set_source_files_properties(${messages} PROPERTIES GENERATED TRUE QT_RESOURCE_ALIAS messages.json)
qt_add_resources(bacuri-vms-client-site site_messages PREFIX /site FILES ${messages})

set(qml_dir ${CMAKE_CURRENT_BINARY_DIR}/qml/Bacuri/Vms/Client)
set(design_dir ${CMAKE_CURRENT_SOURCE_DIR}/../design/bacuri)
add_subdirectory(src/settings)
add_subdirectory(src/ui)
add_subdirectory(src/commands)
add_subdirectory(src/live)
add_subdirectory(src/archive)
add_subdirectory(src/export)
add_subdirectory(src/alerts)
add_subdirectory(src/maps)
add_subdirectory(src/administration)
add_subdirectory(src/app)

include(check_features.cmake)
string(JOIN "|" feature_names ${feature_modules} investigations)
add_custom_target(desktop-architecture
    COMMAND ${CMAKE_COMMAND} -DSOURCE_DIR=${CMAKE_CURRENT_SOURCE_DIR}/src
        -P ${CMAKE_CURRENT_SOURCE_DIR}/check_features.cmake
    VERBATIM)
foreach(module IN LISTS feature_modules core_modules)
    set(target bacuri-vms-client-${module})
    add_dependencies(${target} desktop-architecture)
    get_target_property(dependencies ${target} LINK_LIBRARIES)
    get_target_property(interface ${target} INTERFACE_LINK_LIBRARIES)
    foreach(dependency IN LISTS dependencies interface)
        if(dependency MATCHES "(^|[^A-Za-z0-9_-])bacuri-vms-client-(app|${feature_names})(plugin)?([^A-Za-z0-9_]|$)")
            message(FATAL_ERROR "${target} cannot link ${dependency}")
        endif()
    endforeach()
endforeach()
qt_add_executable(bacuri-vms-client src/app/main.cpp)
target_link_libraries(bacuri-vms-client PRIVATE bacuri-vms-client-app bacuri-vms-client-appplugin)
add_subdirectory(tools/catalog)
# Project QML plugins are linked explicitly. Debian supplies the Qt imports as runtime plugins.
set_target_properties(bacuri-vms-client PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)

if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(bacuri-preview-test-peer tests/preview_peer.cpp)
    target_link_libraries(bacuri-preview-test-peer PRIVATE PkgConfig::GST)
    qt_add_executable(bacuri-vms-client-shell-tests tests/shell_test.cpp tests/four_camera_archive.cpp)
    set_target_properties(bacuri-vms-client-shell-tests PROPERTIES QT_QML_MODULE_NO_IMPORT_SCAN TRUE)
    target_link_libraries(bacuri-vms-client-shell-tests PRIVATE bacuri-vms-client-app
        bacuri-vms-client-catalog-uiplugin bacuri-vms-client-media Qt6::Test)
    foreach(scale 1 1.25 1.5 2 mixed operator)
        add_test(NAME workstation.shell.${scale} COMMAND sh ${PROJECT_SOURCE_DIR}/../tests/desktop/shell.sh
            $<TARGET_FILE:bacuri-vms-client-shell-tests> ${scale} ${PROJECT_BINARY_DIR}/../reports/shell)
        set_tests_properties(workstation.shell.${scale} PROPERTIES TIMEOUT 60)
    endforeach()
    add_test(NAME workstation.shell.profiles COMMAND sh ${PROJECT_SOURCE_DIR}/../tests/desktop/shell.sh
        $<TARGET_FILE:bacuri-vms-client-shell-tests> 1 ${PROJECT_BINARY_DIR}/../reports/profiles)
    set_tests_properties(workstation.shell.profiles PROPERTIES TIMEOUT 60
        ENVIRONMENT BACURI_SHELL_TEST_CASE=profileAndInvestigation)
    add_test(NAME workstation.shell.wall COMMAND sh ${PROJECT_SOURCE_DIR}/../tests/desktop/shell.sh
        $<TARGET_FILE:bacuri-vms-client-shell-tests> 1 ${PROJECT_BINARY_DIR}/../reports/wall)
    set_tests_properties(workstation.shell.wall PROPERTIES TIMEOUT 60
        ENVIRONMENT BACURI_SHELL_TEST_CASE=wallLayouts)
    add_test(NAME workstation.shell.export-queue COMMAND sh ${PROJECT_SOURCE_DIR}/../tests/desktop/shell.sh
        $<TARGET_FILE:bacuri-vms-client-shell-tests> 1 ${PROJECT_BINARY_DIR}/../reports/export-queue)
    set_tests_properties(workstation.shell.export-queue PROPERTIES TIMEOUT 60
        ENVIRONMENT BACURI_SHELL_TEST_CASE=exportQueue)
    find_package(GTest REQUIRED)
    add_executable(bacuri-vms-client-tests tests/frame_stats_test.cpp tests/sign_in_test.cpp tests/pending_reply_test.cpp)
    target_link_libraries(bacuri-vms-client-tests PRIVATE
        bacuri-vms-client-diagnostics bacuri-vms-client-site GTest::gtest_main)
    include(GoogleTest)
    gtest_discover_tests(bacuri-vms-client-tests)
endif()
