#include "textlt/connect/pairing.hpp"
#include "../src/path_utils.hpp"

#include <iostream>
#include <thread>

using namespace textlt::connect;
using namespace std::chrono_literals;
using Stage = PairingStatus::Stage;

void Check(bool ok, const std::string& error) {
    if (!ok) throw std::runtime_error(error);
}

PairingStatus Wait(PairingSession& session, Stage stage) {
    for (unsigned i = 0; i < 500; ++i) {
        auto s = session.Status();
        if (s.stage == stage && (stage != Stage::Searching || !s.nearby.empty())) return s;
        Check(s.stage != Stage::Failed, s.error);
        std::this_thread::sleep_for(10ms);
    }
    throw std::runtime_error("Pairing timed out");
}

struct Identity {
    std::filesystem::path path = CreateTextLTIdentity(std::filesystem::temp_directory_path()).value();
    std::string file = textlt::Utf8FromPath(path);
    ~Identity() { std::error_code ec; std::filesystem::remove(path, ec); }
};

int main() try {
    Identity a, b;
    for (bool cancel : {false, true}) {
        PairingSession first({"127.0.0.1", "first", "Laptop"}, 53327, a.file, a.file, {});
        {
            PairingSession second({"127.0.0.1", "second", "Desktop"}, 53328, b.file, b.file, {});
            Check(Wait(first, Stage::Searching).nearby.front().id == "second", "Wrong peer");
            first.Select("second");
            auto left = Wait(first, Stage::Compare);
            auto right = Wait(second, Stage::Compare);
            Check(left.digits.size() == 6 && left.digits == right.digits, "Comparison failed");
            Check(left.peer.fingerprint == TextLTCertificateFingerprint(b.file) &&
                  right.peer.fingerprint == TextLTCertificateFingerprint(a.file), "Incorrect certificates");
            first.Confirm("wrong");
            Check(first.Status().stage == Stage::Compare, "Accepted wrong code");
            first.Confirm(left.digits);
            Wait(first, Stage::Waiting);
            if (!cancel) {
                second.Confirm(right.digits);
                Check(Wait(first, Stage::Complete).peer.port == 53328, "Wrong port");
                Check(Wait(second, Stage::Complete).peer.id == "first", "Wrong ID");
            }
        }
        if (cancel) Wait(first, Stage::Failed);
    }
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
