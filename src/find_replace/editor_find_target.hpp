#pragma once

#include <functional>

#include "editor_component.hpp"
#include "find_replace/find_target.hpp"

namespace textlt {

// Find target backed by the active document editor pane.
class EditorFindTarget : public FindTarget {
public:
    using Provider = std::function<EditorComponent*()>;

    explicit EditorFindTarget(Provider provider);

    bool IsAvailable() const override;
    bool SupportsReplace() const override;
    const char* ScopeLabel() const override { return "Current document"; }
    std::string UnavailableMessage() const override;
    std::uint64_t Version() const override;

    std::vector<FindResult> Find(const std::string& query,
        const FindOptions& options, std::size_t limit, std::size_t& total) override;
    void Activate(std::size_t index) override;
    bool ReplaceAt(std::size_t index, const std::string& replacement,
        std::string& error) override;
    bool ReplaceAll(const std::string& replacement, std::size_t expected_count,
        std::string& error) override;
    void ClearHighlights() override;

private:
    EditorComponent* Editor() const;

    Provider provider_;
};

} // namespace textlt
