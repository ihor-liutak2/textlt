#pragma once

#include <filesystem>
#include <string>

#include "actions/action_model.hpp"

namespace textlt::actions {

class ActionSerializer {
public:
    // The document uses the current schema in memory. source_version reports
    // the version on disk so the caller can back up and rewrite older files.
    static bool Load(const std::filesystem::path& path, ActionsDocument& document,
        std::string& error, int* source_version = nullptr);
    static bool Save(const std::filesystem::path& path, const ActionsDocument& document,
        std::string& error);
};

} // namespace textlt::actions
