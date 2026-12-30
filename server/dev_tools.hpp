// Developer tools built into sixm-server (docs/developers/). Each runs instead of the server and
// exits; none needs a game, an account, TLS or a database:
//
//   sixm-server --new-resource <id> [--dir <resources folder>] [--ui]
//       creates <dir>/<id>/ with resource.toml, main.lua, test.lua, README.md and, with --ui, a page
//       in ui/<page>/ that calls the resource's UI method and receives its events;
//   sixm-server --check-resources <resources folder> [<more folders>] [--config <gameplay.toml>]
//       reads every manifest, checks dependencies (missing, versions, cycles), Lua syntax (with file
//       and line) and the permissions each resource requests against [grants]; exit code 1 on errors;
//   sixm-server --test-resource <resource folder> [--test <file>]
//       runs the resource's test.lua with sdk/lua/sixm_test.lua inside the server's own Lua sandbox.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace sixm::dev {

/// True when the first argument names a developer tool.
[[nodiscard]] bool isTool(std::string_view firstArgument);
/// Runs the tool named by argv[1]; returns the process exit code. Writes to standard output.
int run(int argc, char **argv);

// The pieces, for tests.
struct NewResource {
    std::string id;
    std::string directory = "resources";
    bool ui = false;
};
/// Why `id` cannot be a resource id, or empty when it can (the manifest rules of MSix scripting).
[[nodiscard]] std::string idProblem(const std::string &id);
/// Creates the resource; returns the files written, or throws std::runtime_error with the reason.
std::vector<std::string> createResource(const NewResource &request);

} // namespace sixm::dev
