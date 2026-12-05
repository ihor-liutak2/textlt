#include "notes/note_repository.hpp"

#include "path_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <optional>
#include <system_error>

#include "notes/note_serializer.hpp"

namespace textlt::notes {
namespace {

std::string Lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

std::optional<std::string> EnvironmentVariable(const char* name) {
#ifdef _MSC_VER
    char* raw_value = nullptr;
    std::size_t value_size = 0;
    const auto result = _dupenv_s(&raw_value, &value_size, name);
    const std::unique_ptr<char, decltype(&std::free)> value(raw_value, &std::free);
    if (result != 0 || !value) return std::nullopt;
    return std::string(value.get());
#else
    if (const char* value = std::getenv(name)) return std::string(value);
    return std::nullopt;
#endif
}

} // namespace

NoteRepository::NoteRepository(std::filesystem::path root)
    : root_(root.empty() ? DefaultRoot() : std::move(root)) {}

std::filesystem::path NoteRepository::DefaultRoot() {
#ifdef _WIN32
    if (const auto local_app_data = EnvironmentVariable("LOCALAPPDATA"))
        return std::filesystem::path(*local_app_data) / "textlt" / "notes";
#elif defined(__APPLE__)
    if (const auto home = EnvironmentVariable("HOME")) return std::filesystem::path(*home) / "Library" / "Application Support" / "textlt" / "notes";
#else
    if (const auto value = EnvironmentVariable("XDG_DATA_HOME")) return std::filesystem::path(*value) / "textlt" / "notes";
    if (const auto home = EnvironmentVariable("HOME")) return std::filesystem::path(*home) / ".local" / "share" / "textlt" / "notes";
#endif
    return std::filesystem::current_path() / ".textlt" / "notes";
}

bool NoteRepository::LoadOrCreateDeviceId(std::string& error) {
    const auto path = root_ / "device_id";
    if (std::filesystem::exists(path)) {
        std::ifstream input(path); std::getline(input, device_id_);
        if (!device_id_.empty()) return true;
    }
    std::error_code ec; std::filesystem::create_directories(root_, ec);
    if (ec) { error = ec.message(); return false; }
    device_id_ = GenerateUuid();
    std::ofstream output(path, std::ios::trunc); output << device_id_ << '\n';
    if (!output) { error = "Could not persist notes device ID."; return false; }
    return true;
}

bool NoteRepository::Load(std::string& warning) {
    notes_.clear(); sections_.clear(); warning.clear();
    std::string error;
    if (!LoadOrCreateDeviceId(error)) { warning = error; return false; }
    if (!NoteSerializer::LoadSections(root_ / "sections.json", sections_, error)) warning = error;
    const auto items = root_ / "items";
    std::error_code ec; std::filesystem::create_directories(items, ec);
    if (ec) { warning = ec.message(); return false; }
    for (const auto& entry : std::filesystem::directory_iterator(items, ec)) {
        if (!entry.is_regular_file() || entry.path().extension() != ".tlnote") continue;
        NoteDocument note; std::string note_error;
        if (NoteSerializer::LoadNote(entry.path(), note, note_error)) notes_.push_back(std::move(note));
        else if (warning.empty()) warning = Utf8FromPath(entry.path().filename()) + ": " + note_error;
    }
    std::sort(notes_.begin(), notes_.end(), [](const auto& left, const auto& right) { return left.updated_at > right.updated_at; });
    return true;
}

std::filesystem::path NoteRepository::NotePath(const std::string& id) const { return root_ / "items" / (id + ".tlnote"); }

bool NoteRepository::Save(NoteDocument& note, std::string& error) {
    const std::string saved = UtcNow();
    note.modified_by_device_id = device_id_;
    NoteDocument copy = note; copy.saved_at = saved;
    if (!NoteSerializer::SaveNote(copy, NotePath(note.id), error)) return false;
    note.saved_at = saved; return true;
}

bool NoteRepository::SaveSections(std::string& error) const { return NoteSerializer::SaveSections(sections_, root_ / "sections.json", error); }

bool NoteRepository::MoveToTrash(NoteDocument& note, std::string& error) {
    NoteDocument updated = note;
    updated.deleted_at = UtcNow();
    updated.updated_at = *updated.deleted_at;
    ++updated.revision;
    if (!Save(updated, error)) return false;
    note = std::move(updated);
    return true;
}
bool NoteRepository::Restore(NoteDocument& note, std::string& error) { note.deleted_at.reset(); note.updated_at = UtcNow(); ++note.revision; return Save(note, error); }

bool NoteRepository::PermanentlyDelete(const std::string& id, std::string& error) {
    const auto found = std::find_if(notes_.begin(), notes_.end(),
        [&](const NoteDocument& note) { return note.id == id; });
    if (found == notes_.end() || !found->deleted_at) {
        error = "Only notes in Trash can be permanently deleted.";
        return false;
    }
    std::error_code remove_error;
    const bool removed = std::filesystem::remove(NotePath(id), remove_error);
    if (remove_error) {
        error = remove_error.message();
        return false;
    }
    if (!removed && std::filesystem::exists(NotePath(id))) {
        error = "Could not remove the note file.";
        return false;
    }
    notes_.erase(found);
    return true;
}

bool NoteRepository::EmptyTrash(std::string& error) {
    std::vector<std::string> ids;
    for (const NoteDocument& note : notes_) {
        if (note.deleted_at) ids.push_back(note.id);
    }
    for (const std::string& id : ids) {
        if (!PermanentlyDelete(id, error)) return false;
    }
    return true;
}

NoteSection& NoteRepository::CreateSection(const std::string& name) {
    const std::string now = UtcNow();
    sections_.push_back({GenerateUuid(), name, now, now, std::nullopt, std::nullopt, false});
    return sections_.back();
}

std::string NoteRepository::UniqueSectionName(const std::string& base, const std::string& exclude_id) const {
    std::string candidate = base.empty() ? "Project" : base;
    auto taken = [&](const std::string& name) {
        const std::string lower = Lower(name);
        return std::any_of(sections_.begin(), sections_.end(), [&](const NoteSection& section) {
            return !section.deleted_at && section.id != exclude_id && Lower(section.name) == lower;
        });
    };
    if (!taken(candidate)) return candidate;
    for (int suffix = 2; ; ++suffix) {
        std::string next = candidate + " (" + std::to_string(suffix) + ")";
        if (!taken(next)) return next;
    }
}

NoteSection* NoteRepository::FindProjectSection(const std::string& project_id) {
    const auto found = std::find_if(
        sections_.begin(), sections_.end(),
        [&](const NoteSection& section) {
            return !section.deleted_at && section.project_id && *section.project_id == project_id;
        });
    return found == sections_.end() ? nullptr : &*found;
}

const NoteSection* NoteRepository::FindProjectSection(const std::string& project_id) const {
    const auto found = std::find_if(
        sections_.begin(), sections_.end(),
        [&](const NoteSection& section) {
            return !section.deleted_at && section.project_id && *section.project_id == project_id;
        });
    return found == sections_.end() ? nullptr : &*found;
}

NoteSection* NoteRepository::EnsureProjectSection(
    const std::string& project_id,
    const std::string& project_name,
    std::string& error) {
    error.clear();
    if (project_id.empty()) {
        error = "Project is not available.";
        return nullptr;
    }
    if (NoteSection* existing = FindProjectSection(project_id)) return existing;

    const std::string now = UtcNow();
    sections_.push_back({
        GenerateUuid(),
        UniqueSectionName(project_name),
        now,
        now,
        std::nullopt,
        project_id,
        true,
    });
    if (!SaveSections(error)) {
        sections_.pop_back();
        if (error.empty()) error = "Could not save notes groups.";
        return nullptr;
    }
    return &sections_.back();
}

bool NoteRepository::UpdateProjectSectionName(
    const std::string& project_id, const std::string& project_name, std::string& error) {
    error.clear();
    NoteSection* section = FindProjectSection(project_id);
    if (!section) return true;
    std::string name = UniqueSectionName(project_name, section->id);
    if (section->name == name) return true;

    NoteSection previous = *section;
    section->name = std::move(name);
    section->updated_at = UtcNow();
    if (SaveSections(error)) return true;
    *section = std::move(previous);
    return false;
}

bool NoteRepository::ConvertSectionToGeneral(const std::string& id, std::string& error) {
    error.clear();
    auto found = std::find_if(
        sections_.begin(), sections_.end(),
        [&](const NoteSection& section) { return section.id == id && !section.deleted_at; });
    if (found == sections_.end()) {
        error = "Group was not found.";
        return false;
    }
    if (!found->project_id) return true;
    NoteSection previous = *found;
    found->project_id.reset();
    found->auto_named = false;
    found->updated_at = UtcNow();
    if (SaveSections(error)) return true;
    *found = std::move(previous);
    return false;
}

bool NoteRepository::RelinkSectionToProject(
    const std::string& id,
    const std::string& project_id,
    const std::string& project_name,
    std::string& resulting_id,
    std::string& error) {
    resulting_id.clear();
    if (project_id.empty()) {
        error = "Project is not available.";
        return false;
    }
    auto source = std::find_if(
        sections_.begin(), sections_.end(),
        [&](const NoteSection& section) { return section.id == id && !section.deleted_at; });
    if (source == sections_.end()) {
        error = "Group was not found.";
        return false;
    }
    if (source->project_id && *source->project_id == project_id) {
        resulting_id = source->id;
        return true;
    }

    NoteSection* target = FindProjectSection(project_id);
    if (!target) {
        source->project_id = project_id;
        source->auto_named = true;
        if (!project_name.empty()) source->name = UniqueSectionName(project_name, source->id);
        source->updated_at = UtcNow();
        if (!SaveSections(error)) return false;
        resulting_id = source->id;
        return true;
    }

    // The project already owns a group: preserve the orphaned group's notes
    // by moving them into the managed group, then retire the orphan.
    const std::string target_id = target->id;
    for (NoteDocument& note : notes_) {
        if (!note.section_id || *note.section_id != id) continue;
        note.section_id = target_id;
        note.updated_at = UtcNow();
        ++note.revision;
        if (!Save(note, error)) return false;
    }
    source->deleted_at = UtcNow();
    source->updated_at = *source->deleted_at;
    // The merge may have removed the only group that was blocking the
    // project's original name; normalize the managed group now.
    if (!project_name.empty()) {
        target->name = UniqueSectionName(project_name, target->id);
        target->auto_named = true;
        target->updated_at = UtcNow();
    }
    if (!SaveSections(error)) return false;
    resulting_id = target_id;
    return true;
}

bool NoteRepository::RenameSection(const std::string& id, const std::string& name, std::string& error) {
    auto found = std::find_if(sections_.begin(), sections_.end(), [&](const auto& value) { return value.id == id; });
    if (found == sections_.end() || found->deleted_at) { error = "Section was not found."; return false; }
    if (found->project_id) { error = "Project groups cannot be renamed; keep the group as General first."; return false; }
    found->name = name; found->updated_at = UtcNow(); return SaveSections(error);
}

bool NoteRepository::DeleteSection(const std::string& id, std::string& error) {
    auto found = std::find_if(
        sections_.begin(), sections_.end(),
        [&](const NoteSection& section) { return section.id == id && !section.deleted_at; });
    if (found == sections_.end()) {
        error = "Section was not found.";
        return false;
    }
    if (found->project_id) {
        error = "Project groups cannot be deleted; keep the group as General first.";
        return false;
    }
    for (auto& note : notes_) {
        if (!note.section_id || *note.section_id != id) continue;
        note.section_id.reset();
        note.updated_at = UtcNow();
        ++note.revision;
        if (!Save(note, error)) return false;
    }
    found->deleted_at = UtcNow();
    found->updated_at = *found->deleted_at;
    return SaveSections(error);
}

} // namespace textlt::notes
