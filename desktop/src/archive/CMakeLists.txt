add_library(bacuri-vms-client-archive STATIC archive_commands.cpp intervals.cpp archive_query.cpp archive_timeline.cpp archive_player.cpp archive_player.hpp investigation.cpp investigation.hpp)
target_link_libraries(bacuri-vms-client-archive PUBLIC bacuri-vms-client-commands bacuri-vms-client-media)
qt_extract_metatypes(bacuri-vms-client-archive)
