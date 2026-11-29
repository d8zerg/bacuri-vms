#pragma once

#include <stop_token>
#include <string>

namespace bacuri::vms::control
{
void publish_site(std::stop_token stop, const std::string& origin, const std::string& browser_host,
                  const std::string& encoded_name, const std::string& id);
}
