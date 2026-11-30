#include "git_manager.hpp"

#include <sstream>
#include <utility>

namespace textlt {

GitManager::CommandResult GitManager::ListStashes(std::vector<StashEntry>& entries) {
    entries.clear();
    // A percent-based --format string can be expanded by cmd.exe before Git
    // sees it. Use a built-in format, with stable English field names.
    auto result = RunGitCommand({
        "--no-pager", "stash", "list", "--pretty=fuller", "--date=iso",
        "--no-color", "--no-decorate", "--no-abbrev-commit", "--no-show-signature"}, true);
    if (!result.success()) return result;

    StashEntry entry;
    bool has_message = false;
    const auto append_entry = [&] {
        if (entry.hash.empty()) return true;
        if (entry.date.empty() || !has_message) return false;
        // The unfiltered reflog is newest first. --date=iso makes Git display
        // timestamp selectors (which can repeat), so use the entry's position.
        entry.ref = "stash@{" + std::to_string(entries.size()) + "}";
        // Git records the original branch in the reflog subject, not a separate field.
        const size_t prefix = entry.message.compare(0, 3, "On ") == 0 ? 3 :
            (entry.message.compare(0, 7, "WIP on ") == 0 ? 7 : 0);
        const auto colon = entry.message.find(": ", prefix);
        if (prefix && colon != std::string::npos) {
            entry.branch = entry.message.substr(prefix, colon - prefix);
            if (entry.branch == "(no branch)") entry.branch.clear();
            entry.message.erase(0, colon + 2);
        }
        entries.push_back(std::move(entry));
        entry = {};
        has_message = false;
        return true;
    };

    bool valid = true;
    std::istringstream lines(result.output);
    for (std::string line; std::getline(lines, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("commit ", 0) == 0) {
            if (!append_entry()) {
                valid = false;
                break;
            }
            entry.hash = Trim(line.substr(7));
        } else if (line.rfind("Reflog message: ", 0) == 0) {
            entry.message = line.substr(16);
            has_message = true;
        } else if (line.rfind("CommitDate:", 0) == 0) {
            entry.date = Trim(line.substr(11));
        }
    }
    if (!valid || !append_entry() || (entries.empty() && !Trim(result.output).empty())) {
        entries.clear();
        result.exit_code = -1;
        result.output += "\nCould not parse Git stash list metadata.";
    }
    return result;
}

GitManager::StashCapabilities GitManager::GetStashCapabilities() {
    // Prefer Git's option list for shell completion over the human-readable
    // synopsis, which has changed across versions. Neither probe writes a stash.
    const auto completion = RunGitCommand({"stash", "push", "--git-completion-helper"}, true);
    if (completion.success()) {
        bool has_message = false;
        bool has_untracked = false;
        bool has_staged = false;
        std::istringstream options(completion.output);
        for (std::string option; options >> option;) {
            has_message |= option == "--message=";
            has_untracked |= option == "--include-untracked";
            has_staged |= option == "--staged";
        }
        if (has_message && has_untracked) return {true, has_staged};
    }

    // Older builds may lack completion support. Help normally exits nonzero.
    const auto help = RunGitCommand({"stash", "push", "-h"}, true).output;
    const bool push = help.find("git stash [push [") != std::string::npos ||
                      help.find("git stash [push] [") != std::string::npos ||
                      help.find("git stash push [") != std::string::npos;
    return {
        push,
        push && (help.find("--staged") != std::string::npos ||
                 help.find("--[no-]staged") != std::string::npos),
    };
}

GitManager::StashResult GitManager::CreateStash(
    const std::string& message, const StashOptions& options) {
    if (options.staged_only && (options.include_untracked || options.keep_index)) {
        return {{-1, "Staged changes only cannot be combined with other stash options."}};
    }
    if (message.find('\0') != std::string::npos ||
        message.find_first_of("\r\n") != std::string::npos) {
        return {{-1, "The stash message must be a single line."}};
    }
#ifdef _WIN32
    // The existing Git runner goes through cmd.exe on Windows. Do not let
    // free-form text change cmd's quote state or expand environment variables.
    if (message.find_first_of("\"%!") != std::string::npos ||
        (!message.empty() && message.back() == '\\')) {
        return {{-1, "This stash message contains characters unsupported by the Windows Git runner."}};
    }
#endif
    const auto capabilities = GetStashCapabilities();
    if (!capabilities.push) {
        return {{-1, "The installed Git does not support git stash push."}};
    }
    if (options.staged_only && !capabilities.staged_only) {
        return {{-1, "The installed Git does not support git stash push --staged."}};
    }

    std::vector<std::string> args = {"stash", "push", "-m", message};
    if (options.include_untracked) args.push_back("--include-untracked");
    if (options.keep_index) args.push_back("--keep-index");
    if (options.staged_only) args.push_back("--staged");
    auto result = RunGitCommand(args, true);
    const auto output = Trim(result.output);
    const auto last_line = output.substr(output.find_last_of('\n') + 1);
    const auto outcome = !result.success() ? StashOutcome::Failed :
        (last_line == "No local changes to save" ? StashOutcome::NoChanges : StashOutcome::Success);
    return {std::move(result), outcome};
}

GitManager::CommandResult GitManager::ResolveStash(
    const StashEntry& stash, std::string& ref, bool removes_entry) {
    std::vector<StashEntry> entries;
    auto result = ListStashes(entries);
    if (!result.success()) return result;

    size_t matches = 0;
    for (const auto& entry : entries) {
        if (entry.hash == stash.hash) {
            ++matches;
            ref = "refs/" + entry.ref;
        }
    }
    if (matches == 0) return {-1, "The selected stash no longer exists."};
    if (removes_entry && matches > 1) {
        return {-1, "Multiple stash entries have the same commit; cannot safely identify the entry to remove."};
    }
    result = RunGitCommand({"rev-parse", "--verify", ref});
    if (result.success() && Trim(result.output) != stash.hash) {
        return {-1, "The stash list changed during validation. Refresh and try again."};
    }
    return result;
}

GitManager::StashResult GitManager::RestoreStash(
    const StashEntry& stash, bool pop, bool restore_index) {
    std::string ref;
    auto result = ResolveStash(stash, ref, pop);
    if (!result.success()) return {std::move(result)};

    // Don't let a configured rerere silently resolve conflicts for the editor.
    std::vector<std::string> args = {
        "-c", "rerere.enabled=false", "-c", "stash.index=false", "stash", pop ? "pop" : "apply"};
    if (restore_index) args.push_back("--index");
    // Apply accepts the immutable object. Pop must use a stash reflog entry.
    args.push_back(pop ? ref : stash.hash);
    result = RunGitCommand(args, true);
    if (result.success()) return {std::move(result), StashOutcome::Success};

    // A failed git stash pop retains the entry. Don't attempt cleanup or reset.
    const auto unmerged = RunGitCommand({"ls-files", "--unmerged"});
    const bool conflicts = (unmerged.success() && !unmerged.output.empty()) ||
        result.output.find("conflicts in index") != std::string::npos;
    return {std::move(result), conflicts ? StashOutcome::Conflicts : StashOutcome::Failed};
}

GitManager::CommandResult GitManager::DropStash(const StashEntry& stash) {
    std::string ref;
    auto result = ResolveStash(stash, ref, true);
    if (!result.success()) return result;
    return RunGitCommand({"stash", "drop", ref});
}

GitManager::CommandResult GitManager::StashFiles(const StashEntry& stash) {
    std::string ref;
    auto result = ResolveStash(stash, ref);
    if (!result.success()) return result;
    return RunGitCommand({
        "--no-pager", "-c", "color.ui=false", "stash", "show", "-u", "--name-only", stash.hash});
}

GitManager::CommandResult GitManager::StashDiff(const StashEntry& stash) {
    std::string ref;
    auto result = ResolveStash(stash, ref);
    if (!result.success()) return result;
    return RunGitCommand({"--no-pager", "-c", "color.ui=false", "stash", "show",
                          "-p", "-u", "--no-ext-diff", "--no-textconv", stash.hash});
}

} // namespace textlt
