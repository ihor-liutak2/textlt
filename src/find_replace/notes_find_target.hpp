#pragma once

#include <functional>

#include "find_replace/find_target.hpp"
#include "notes/notes_workspace_component.hpp"

namespace textlt {

class NotesFindTarget : public FindTarget {
public:
    using Provider = std::function<notes::NotesWorkspaceComponent*()>;

    explicit NotesFindTarget(Provider provider);

    bool IsAvailable() const override;
    bool SupportsReplace() const override;
    const char* ScopeLabel() const override { return "Current note"; }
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
    notes::NotesWorkspaceComponent* Notes() const;

    Provider provider_;
};

} // namespace textlt
