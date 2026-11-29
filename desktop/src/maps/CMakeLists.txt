add_library(bacuri-vms-client-maps STATIC map_scene.cpp map_scene.hpp map_management.cpp map_management.hpp)
target_link_libraries(bacuri-vms-client-maps PUBLIC bacuri-vms-client-site)
qt_extract_metatypes(bacuri-vms-client-maps)
