#pragma once

#include <drogon/drogon.h>

#include <string>

namespace hub {
class Application;
}

namespace hub::transport {

drogon::HttpResponsePtr DispatchGit(Application& application,
                                     const drogon::HttpRequestPtr& request,
                                     const std::string& request_id);

}
