#pragma once

#include "../cli_runtime.hpp"

#include <filesystem>
#include <string>
#include <vector>

namespace hub::cli::commands {

int AuthCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                const std::filesystem::path& config_path,
                const std::vector<std::string>& tokens);
int UserCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                const std::vector<std::string>& tokens);
int TeamCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                const std::vector<std::string>& tokens);
int GrantCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                 const std::vector<std::string>& tokens);
int ProjectCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                   const std::vector<std::string>& tokens);
int AttachmentCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                      const std::vector<std::string>& tokens);
int RepoCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                const std::vector<std::string>& tokens);
int GitCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
               const std::vector<std::string>& tokens);
int ServiceAccountCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                          const std::vector<std::string>& tokens);
int RunnerCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                  const std::vector<std::string>& tokens);
int ReleaseCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                   const std::vector<std::string>& tokens);
int EnvironmentCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                       const std::vector<std::string>& tokens);
int DeploymentCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
                      const std::vector<std::string>& tokens);
int SshCommand(hub::cli::Globals& globals, const hub::cli::Config& config,
               const std::vector<std::string>& tokens);

}  // namespace hub::cli::commands
