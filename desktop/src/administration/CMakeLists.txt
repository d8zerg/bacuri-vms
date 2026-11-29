add_library(bacuri-vms-client-administration STATIC camera_setup.cpp camera_setup.hpp)
target_link_libraries(bacuri-vms-client-administration PUBLIC bacuri-vms-client-site)
qt_extract_metatypes(bacuri-vms-client-administration)
