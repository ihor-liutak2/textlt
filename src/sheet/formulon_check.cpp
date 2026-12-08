#include "formulon_check.hpp"

#include <c_api/formulon_c.h>

#include <iostream>
#include <string>
#include <string_view>

namespace textlt {

bool CheckFormulon() {
    constexpr auto german_profile = "mac-365-de_DE";
    constexpr auto english_profile = "mac-365-en_US";
    constexpr std::string_view english = "=SUM(1.5,TRUE)";
    constexpr std::string_view german = "=SUMME(1,5;WAHR)";

    std::cout << "Formulon " << fm_get_version() << '\n';
    const char* result = nullptr;
    if (fm_localize_formula(english.data(), german_profile, nullptr, &result) != FM_STATUS_OK) {
        std::cerr << "Formulon German localization failed: " << fm_get_last_error_message() << '\n';
        return false;
    }
    const std::string localized(result);
    if (localized != german) {
        std::cerr << "Expected " << german << ", got " << localized << '\n';
        return false;
    }

    if (fm_canonicalize_formula(localized.c_str(), german_profile, nullptr, &result) != FM_STATUS_OK) {
        std::cerr << "Formulon German canonicalization failed: " << fm_get_last_error_message() << '\n';
        return false;
    }
    const std::string canonical(result);
    if (canonical != english) {
        std::cerr << "Expected " << english << ", got " << canonical << '\n';
        return false;
    }

    if (fm_localize_formula(canonical.c_str(), english_profile, nullptr, &result) != FM_STATUS_OK) {
        std::cerr << "Formulon English localization failed: " << fm_get_last_error_message() << '\n';
        return false;
    }
    if (result != english) {
        std::cerr << "Expected " << english << ", got " << result << '\n';
        return false;
    }

    std::cout << "Formula locale round trip passed: " << english << " -> " << localized
              << " -> " << result << '\n';
    return true;
}

}  // namespace textlt
