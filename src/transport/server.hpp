#pragma once

#include <cstdint>
#include <memory>
#include <string>

namespace hub {
class Application;
}

namespace hub::transport {

int RunHttpServer(std::shared_ptr<Application> application, const std::string& host,
                  std::uint16_t port);

}
