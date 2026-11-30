#include "git_manager.hpp"

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>

namespace {
namespace fs = std::filesystem;
using textlt::GitManager;
using Outcome = GitManager::StashOutcome;

void Require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

void Git(const char* command) {
    std::cerr << "[git stash] git " << command << '\n';
    const int status = std::system((std::string("git ") + command).c_str());
    Require(status == 0, std::string("git ") + command + " failed (status " +
        std::to_string(status) + ")");
}

void Write(const fs::path& path, const char* content) {
    std::ofstream file(path, std::ios::binary);
    file << content;
    Require(file.good(), path.string());
}

std::string Read(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

struct TestRepository {
    fs::path original = fs::current_path();
    fs::path root = fs::temp_directory_path() / ("textlt-stash-" +
        std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));

    TestRepository() {
        Require(fs::create_directory(root), "Create temporary Git repository directory");
        fs::current_path(root);
    }
    ~TestRepository() {
        std::error_code ec;
        fs::current_path(original, ec);
        fs::remove_all(root, ec);
    }
};

std::vector<GitManager::StashEntry> List(GitManager& git) {
    std::vector<GitManager::StashEntry> entries;
    const auto result = git.ListStashes(entries);
    std::cerr << "[git stash] List exit=" << result.exit_code << ", parsed=" << entries.size()
              << "\nGit output:\n" << result.output << '\n';
    for (const auto& entry : entries) {
        std::cerr << "  " << entry.ref << " " << entry.hash << " | " << entry.date
                  << " | " << entry.branch << " | " << entry.message << '\n';
    }
    Require(result.success(), "Could not list stashes (see Git output above)");
    return entries;
}

const char* OutcomeName(Outcome outcome) {
    switch (outcome) {
        case Outcome::Success: return "success";
        case Outcome::NoChanges: return "no changes";
        case Outcome::Conflicts: return "conflicts";
        case Outcome::Failed: return "failed";
    }
    return "unknown";
}

void Expect(const GitManager::StashResult& result, Outcome expected) {
    std::cerr << "[git stash] Expected " << OutcomeName(expected) << ", got "
              << OutcomeName(result.outcome) << " (exit " << result.command.exit_code << ")\n"
              << result.command.output << '\n';
    Require(result.outcome == expected, "Unexpected stash result (see Git output above)");
}

void Run() {
    TestRepository repo;
    for (const char* key : {"GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR",
                            "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES",
                            "GIT_CONFIG_COUNT", "GIT_CONFIG_PARAMETERS", "GIT_TEMPLATE_DIR"}) {
#ifdef _WIN32
        _putenv_s(key, "");
#else
        unsetenv(key);
#endif
    }
#ifdef _WIN32
    _putenv_s("GIT_CONFIG_GLOBAL", (repo.root / "global-config").string().c_str());
    _putenv_s("GIT_CONFIG_NOSYSTEM", "1");
#else
    setenv("GIT_CONFIG_GLOBAL", (repo.root / "global-config").c_str(), 1);
    setenv("GIT_CONFIG_NOSYSTEM", "1", 1);
#endif
    std::cerr << "[git stash] Temporary repository: " << repo.root << '\n';
    Git("--version");
    Git("init -q");
    Git("symbolic-ref HEAD refs/heads/test-stash");
    Git("config user.name Stash-Test");
    Git("config user.email stash@example.invalid");
    Write(".gitignore", "*.ignored\n");
    Write("a.txt", "base a\n");
    Write("b.txt", "base b\n");
    Git("add .");
    Git("commit -qm baseline");
    Git("branch stash");  // An ambiguous short name must not affect stash operations.
    Git("config stash.index true");

    GitManager git;
    git.SetWorkingDirectory(repo.root);
    git.RefreshNow();
    const auto capabilities = git.GetStashCapabilities();
    std::cerr << "[git stash] Capabilities: push=" << capabilities.push
              << ", staged_only=" << capabilities.staged_only << '\n';
    Require(capabilities.push, "Installed Git does not support stash push");
    Write("private.ignored", "do not stash\n");
    Expect(git.CreateStash("", {}), Outcome::NoChanges);
    Require(List(git).empty(), "Clean working tree created a stash");

    Write("a.txt", "staged a\n");
    Git("add a.txt");
    Write("b.txt", "working b\n");
    Write("new untracked.txt", "new file\n");
    Expect(git.CreateStash("test's changes & more", {}), Outcome::Success);
    Require(Read("a.txt") == "base a\n" && Read("b.txt") == "base b\n", "Tracked files weren't stashed");
    Require(!fs::exists("new untracked.txt") && fs::exists("private.ignored"), "Incorrect untracked handling");
    const auto list = List(git);
    Require(list.size() == 1, "Expected one stash, parsed " + std::to_string(list.size()));
    const auto first = list.front();
    Require(first.ref == "stash@{0}" && first.branch == "test-stash" &&
        first.message == "test's changes & more" && !first.date.empty() && !first.hash.empty(),
        "Stash metadata was not parsed correctly");
    const auto files = git.StashFiles(first);
    Require(files.success() && files.output.find("new untracked.txt") != std::string::npos, files.output);
    const auto patch = git.StashDiff(first);
    Require(patch.success() && patch.output.find("+new file") != std::string::npos &&
        patch.output.find("+staged a") != std::string::npos, patch.output);

    Write("b.txt", "newer stash\n");
    Git("add b.txt");
    Expect(git.CreateStash("newer", {}), Outcome::Success);
    const auto shifted = List(git);
    Require(shifted.size() == 2 && shifted[1].ref == "stash@{1}" && shifted[1].hash == first.hash,
        "Expected shifted stash index");
    Expect(git.RestoreStash(first, false, true), Outcome::Success);
    Require(git.DiffFile("a.txt", true).output.find("+staged a") != std::string::npos &&
        git.DiffFile("b.txt", false).output.find("+working b") != std::string::npos &&
        Read("new untracked.txt") == "new file\n" && List(git).size() == 2,
        "Apply restored the wrong stash or didn't restore staged state");

    const auto drop = git.DropStash(first);
    Require(drop.success(), drop.output);
    const auto remaining = List(git);
    Require(remaining.size() == 1 && remaining.front().hash == shifted[0].hash, "Drop used stale index");
    Require(!git.DropStash(first).success(), "Dropped a different entry after the original was removed");
    Expect(git.RestoreStash(first, true, false), Outcome::Failed);

    Expect(git.CreateStash("keep staged", {true, true, false}), Outcome::Success);
    Require(Read("a.txt") == "staged a\n" && Read("b.txt") == "base b\n" &&
        !fs::exists("new untracked.txt"), "Keep-index didn't preserve just the staged changes");
    Expect(git.CreateStash("invalid", {true, false, true}), Outcome::Failed);
    Expect(git.CreateStash("invalid", {false, true, true}), Outcome::Failed);
    if (capabilities.staged_only) {
        Write("b.txt", "not staged\n");
        Write("loose.txt", "not staged\n");
        Expect(git.CreateStash("only staged", {false, false, true}), Outcome::Success);
        Require(Read("a.txt") == "base a\n" && Read("b.txt") == "not staged\n" && fs::exists("loose.txt"),
            "Staged-only stash included unstaged files");
        Expect(git.RestoreStash(List(git).front(), true, true), Outcome::Success);
        Require(git.DiffFile("a.txt", true).output.find("+staged a") != std::string::npos,
            "Pop didn't restore the index");
    }

    Write("a.txt", "base a\n");
    Git("add a.txt");
    Write("b.txt", "base b\n");
    const auto before_pop = List(git);
    Expect(git.RestoreStash(shifted[0], true, false), Outcome::Success);
    Require(Read("b.txt") == "newer stash\n" && List(git).size() + 1 == before_pop.size(),
        "Pop didn't restore and remove the correct stash");
    Require(git.DiffFile("b.txt", true).output.empty(), "Pop ignored the unchecked index option");

    Expect(git.CreateStash("will conflict", {}), Outcome::Success);
    const auto conflict = List(git).front();
    Write("b.txt", "local uncommitted changes\n");
    Expect(git.RestoreStash(conflict, true, false), Outcome::Failed);
    Require(List(git).front().hash == conflict.hash && Read("b.txt") == "local uncommitted changes\n",
        "A failed pop removed the stash or changed an obstructing local file");
    Write("b.txt", "conflicting commit\n");
    Git("add b.txt");
    Git("commit -qm conflict");
    const auto result = git.RestoreStash(conflict, true, false);
    Expect(result, Outcome::Conflicts);
    Require(!result.command.success() && result.command.output.find("CONFLICT") != std::string::npos &&
        Read("b.txt").find("<<<<<<<") != std::string::npos && List(git).front().hash == conflict.hash,
        "Conflicting pop didn't preserve the entry, diagnostics, or conflict markers");

    fs::create_directory("other");
    fs::current_path(repo.root / "other");
    Git("init -q");
    git.SetWorkingDirectory(repo.root / "other");
    Require(List(git).empty(), "List used the cached root from a prior repository");
    std::cerr << "[git stash] All checks passed\n";
}
} // namespace

int main() {
    try {
        Run();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
    return 0;
}
