find_package(LibArchive REQUIRED)
add_library(bacuri-vms-client-export STATIC export_commands.cpp export_jobs.cpp fragment_manifest.cpp
    offline_export.cpp offline_export.hpp)
target_include_directories(bacuri-vms-client-export PRIVATE "${root}/src/archive")
target_link_libraries(bacuri-vms-client-export PUBLIC bacuri-vms-client-commands
    PRIVATE bacuri-vms-client-media bacuri-vms-verify Qt6::Concurrent LibArchive::LibArchive PkgConfig::SODIUM)
qt_extract_metatypes(bacuri-vms-client-export)
