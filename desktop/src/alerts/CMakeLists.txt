add_library(bacuri-vms-client-alerts STATIC alert_work.cpp alert_work.hpp)
target_link_libraries(bacuri-vms-client-alerts PUBLIC bacuri-vms-client-site)
qt_extract_metatypes(bacuri-vms-client-alerts)
