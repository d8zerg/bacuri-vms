add_library(bacuri-vms-client-administration STATIC camera_batches.cpp camera_setup.cpp camera_setup.hpp video_rule_editor.cpp video_rule_editor.hpp site_administration.cpp site_administration.hpp)
target_link_libraries(bacuri-vms-client-administration PUBLIC bacuri-vms-client-site)
qt_extract_metatypes(bacuri-vms-client-administration)
