#pragma once

#include <filesystem>

namespace textlt {

bool CheckFormulon();
bool CheckFormulonFile(const std::filesystem::path& path);

}  // namespace textlt
