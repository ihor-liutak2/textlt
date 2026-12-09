#pragma once

#include <cstdint>
#include <vector>

namespace textlt {

// Returns an empty vector when no recognized OOXML namespace spelling changes.
std::vector<uint8_t> NormalizeFormulonXlsx(const std::vector<uint8_t>& input);

} // namespace textlt
