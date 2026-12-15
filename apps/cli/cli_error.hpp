#pragma once

#include <stdexcept>
#include <string>
#include <utility>

namespace hub::cli {

struct CliError : std::runtime_error {
    CliError(int exit_code, std::string code, std::string message, std::string request_id = {})
        : std::runtime_error(std::move(message)),
          exit_code(exit_code),
          code(std::move(code)),
          request_id(std::move(request_id)) {}

    int exit_code;
    std::string code;
    std::string request_id;
};

}
