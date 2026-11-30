set(verify_sources "${CMAKE_CURRENT_LIST_DIR}")
if(NOT TARGET bacuri-vms-identifiers)
    add_library(bacuri-vms-domain STATIC
        "${verify_sources}/../domain/archive.cpp"
        "${verify_sources}/../domain/resources.cpp"
        "${verify_sources}/../domain/time.cpp")
    target_include_directories(bacuri-vms-domain PUBLIC "${verify_sources}/..")
    add_library(bacuri-vms-identifiers STATIC "${verify_sources}/../platform/identifiers.cpp")
    target_link_libraries(bacuri-vms-identifiers PUBLIC bacuri-vms-domain)
endif()
add_library(bacuri-vms-manifest STATIC "${verify_sources}/manifest.cpp")
target_link_libraries(bacuri-vms-manifest PUBLIC bacuri-vms-identifiers nlohmann_json::nlohmann_json PRIVATE PkgConfig::SODIUM)
add_library(bacuri-vms-mp4 STATIC "${verify_sources}/mp4.cpp")
target_link_libraries(bacuri-vms-mp4 PUBLIC bacuri-vms-manifest PRIVATE PkgConfig::SODIUM)
add_library(bacuri-vms-verify STATIC "${verify_sources}/verify.cpp")
target_link_libraries(bacuri-vms-verify PUBLIC bacuri-vms-manifest PRIVATE bacuri-vms-mp4 PkgConfig::SODIUM)
add_executable(bacuri-vms-verify-export "${verify_sources}/verify_export.cpp")
target_link_libraries(bacuri-vms-verify-export PRIVATE bacuri-vms-verify PkgConfig::SODIUM)
unset(verify_sources)
