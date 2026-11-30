#include "storage/postgresql/configuration_snapshot.hpp"
#include "modules/maps/configuration.hpp"
namespace bacuri::vms::control::maps
{
void plan_configuration(postgresql::ConfigurationSnapshot& snapshot)
{
    snapshot.section("bacuri_maps.map_catalog_settings");
    snapshot.section("bacuri_maps.floor_plans");
    snapshot.section("bacuri_maps.point_placements");
    snapshot.section("bacuri_maps.camera_neighbors");
}
} // namespace bacuri::vms::control::maps
