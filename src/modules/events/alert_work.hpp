#include "modules/access/session.hpp"
#pragma once
#include "application/control_api/api.hpp"

namespace bacuri::vms::control
{
void shift_handover(const Request&, Response&, const Sessions&, const std::string& site,
                    const std::string& station, const std::string& id);
void alert_work(const Request&, Response&, const Sessions&, const Key&, const std::string& site,
                std::string_view path);
} // namespace bacuri::vms::control
