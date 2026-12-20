// EmbeddedConfig: copies of schemas/*.schema.json and config/*.json built into
// srxr_config (SR-14, IF-06).
// Owner: frontend-dev. Part of srxr_config (src/config).
//
// The schemas in schemas/ are the single source of truth. The build (src/config's
// CMakeLists.txt) reads them, and the default files in config/, into a generated
// source file at configure time, so a program that links srxr_config (the layer inside
// the game above all) never has to find a schema on disk, and a missing config file
// still has its default. Change the JSON file, re-run the build, and the copy follows
// (the configure step depends on the files).
//
// Today: rig.json (schemas/rig.schema.json, config/rig.json).
#pragma once

#include <string_view>

namespace srxr::config {

// The schema text for a config file name, e.g. embeddedSchema("rig.json") is
// schemas/rig.schema.json. Empty for a name with no embedded schema.
std::string_view embeddedSchema(std::string_view fileName);

// The shipped default, e.g. embeddedDefault("rig.json") is config/rig.json. Empty for a
// name with no embedded default.
std::string_view embeddedDefault(std::string_view fileName);

}  // namespace srxr::config
