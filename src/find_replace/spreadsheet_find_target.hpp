#pragma once

#include <functional>
#include <memory>

#include "find_replace/find_target.hpp"
#include "sheet/spreadsheet_session.hpp"

namespace textlt {

class SpreadsheetComponent;

class SpreadsheetFindTarget : public FindTarget {
public:
    using Provider = std::function<std::shared_ptr<SpreadsheetComponent>()>;

    SpreadsheetFindTarget(Provider provider, std::function<void()> focus_editor);
    bool IsAvailable() const override;
    bool SupportsReplace() const override { return false; }
    bool OffersReplaceMode() const override { return false; }
    const char* ScopeLabel() const override { return "Current sheet"; }
    std::string UnavailableMessage() const override { return "No active worksheet"; }
    uint64_t Version() const override;
    std::vector<FindResult> Find(const std::string& query, const FindOptions& options,
        size_t limit, size_t& total) override;
    void Activate(size_t index) override;
    bool ReplaceAt(size_t, const std::string&, std::string& error) override;
    bool ReplaceAll(const std::string&, size_t, std::string& error) override;
    void ClearHighlights() override { addresses_.clear(); }

private:
    Provider provider_;
    std::function<void()> focus_editor_;
    std::vector<CellAddress> addresses_;
    uint64_t version_ = 0;
};

} // namespace textlt
