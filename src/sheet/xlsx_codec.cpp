#include "sheet/xlsx_codec.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <pugixml.hpp>

#include <array>
#include <charconv>
#include <cstdio>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace textlt {
namespace {

constexpr char kSheetNamespace[] = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
constexpr char kOfficeRelationships[] = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr char kPackageRelationships[] = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr char kWorkbookPath[] = "xl/workbook.xml";

[[noreturn]] void Invalid(std::string message) {
    throw std::runtime_error("Invalid XLSX: " + message);
}

void CheckArchive(int status, archive* zip, const char* action) {
    if (status == ARCHIVE_OK) return;
    const auto* detail = archive_error_string(zip);
    throw std::runtime_error(std::string(action) + (detail ? ": " + std::string(detail) : ""));
}

std::FILE* OpenWorkbook(const std::filesystem::path& path) {
#ifdef _WIN32
    return _wfopen(path.c_str(), L"rb");
#else
    return std::fopen(path.c_str(), "rb");
#endif
}

int RewindWorkbook(std::FILE* file) {
#ifdef _WIN32
    const int fd = _fileno(file);
    if (_lseeki64(fd, 0, SEEK_SET) == 0) return fd;
#else
    const int fd = fileno(file);
    if (lseek(fd, 0, SEEK_SET) == 0) return fd;
#endif
    throw std::runtime_error("Unable to seek in XLSX.");
}

using Parts = std::map<std::string, std::string>;

Parts ReadParts(std::FILE* file, std::set<std::string> wanted) {
    std::unique_ptr<archive, decltype(&archive_read_free)> zip(archive_read_new(), &archive_read_free);
    if (!zip) throw std::runtime_error("Unable to create XLSX reader.");
    CheckArchive(archive_read_support_format_zip_seekable(zip.get()), zip.get(), "Unable to initialize XLSX reader");
    CheckArchive(archive_read_open_fd(zip.get(), RewindWorkbook(file), 10240), zip.get(), "Unable to open XLSX");
    Parts parts;
    archive_entry* entry = nullptr;
    while (!wanted.empty()) {
        const int status = archive_read_next_header(zip.get(), &entry);
        if (status == ARCHIVE_EOF) break;
        CheckArchive(status, zip.get(), "Unable to read XLSX directory");
        const auto* name = archive_entry_pathname_utf8(entry);
        if (!name || wanted.erase(name) == 0) continue;
        auto& content = parts[name];
        std::array<char, 16384> buffer;
        for (;;) {
            const auto size = archive_read_data(zip.get(), buffer.data(), buffer.size());
            if (size == 0) break;
            if (size < 0) CheckArchive(static_cast<int>(size), zip.get(), "Unable to read XLSX part");
            content.append(buffer.data(), static_cast<size_t>(size));
        }
    }
    if (!wanted.empty()) Invalid("missing part " + *wanted.begin());
    return parts;
}

std::string_view LocalName(std::string_view name) {
    const auto colon = name.find(':');
    return colon == name.npos ? name : name.substr(colon + 1);
}

pugi::xml_node Child(pugi::xml_node parent, std::string_view name) {
    for (auto child : parent.children()) {
        if (LocalName(child.name()) == name) return child;
    }
    return {};
}

pugi::xml_node ParsePart(const Parts& parts, const std::string& path, const char* root,
    pugi::xml_document& document) {
    const auto& xml = parts.at(path);
    const auto result = document.load_buffer(xml.data(), xml.size(),
        pugi::parse_default | pugi::parse_ws_pcdata_single);
    if (!result) Invalid(path + ": " + result.description());
    const auto node = document.document_element();
    if (LocalName(node.name()) != root) Invalid("unexpected root in " + path);
    return node;
}

struct Relationship {
    std::string type;
    std::string part;
};

std::string ResolveTarget(const std::filesystem::path& source, std::string_view target) {
    std::string decoded;
    for (size_t index = 0; index < target.size(); ++index) {
        if (target[index] != '%') {
            decoded += target[index];
            continue;
        }
        unsigned byte = 0;
        if (target.size() - index < 3) Invalid("invalid part URI");
        const auto end = target.data() + index + 3;
        const auto parsed = std::from_chars(target.data() + index + 1, end, byte, 16);
        if (parsed.ec != std::errc{} || parsed.ptr != end || byte == 0) Invalid("invalid part URI");
        decoded += static_cast<char>(byte);
        index += 2;
    }
    if (decoded.empty() || decoded.find_first_of("\\:") != decoded.npos) Invalid("invalid part path");
    const auto path = std::filesystem::u8path(decoded);
    const auto resolved = (path.has_root_directory() ? path.relative_path() : source.parent_path() / path)
        .lexically_normal();
    if (resolved.empty() || *resolved.begin() == "..") Invalid("invalid part path");
    return resolved.generic_u8string();
}

std::map<std::string, Relationship> ReadRelationships(const Parts& parts, const std::string& rels,
    const std::filesystem::path& source) {
    pugi::xml_document doc;
    const auto root = ParsePart(parts, rels, "Relationships", doc);
    std::map<std::string, Relationship> relationships;
    for (const auto node : root.children()) {
        if (LocalName(node.name()) != "Relationship" ||
            std::string_view(node.attribute("TargetMode").value()) == "External") continue;
        const std::string_view uri = node.attribute("Type").value();
        const auto type = uri.substr(uri.rfind('/') + 1);
        const auto target = type == "officeDocument" || type == "worksheet" || type == "sharedStrings"
            ? ResolveTarget(source, node.attribute("Target").value()) : std::string{};
        relationships.emplace(node.attribute("Id").value(), Relationship{std::string(type), target});
    }
    return relationships;
}

std::string FindPart(const std::map<std::string, Relationship>& relationships, std::string_view type) {
    for (const auto& entry : relationships) {
        if (entry.second.type == type) return entry.second.part;
    }
    return {};
}

size_t ParseIndex(std::string_view value) {
    size_t index = 0;
    const auto end = value.data() + value.size();
    const auto result = std::from_chars(value.data(), end, index);
    if (result.ec != std::errc{} || result.ptr != end) Invalid("invalid cell or row index");
    return index;
}

CellAddress ParseAddress(std::string_view value) {
    size_t column = 0;
    while (!value.empty() && value.front() >= 'A' && value.front() <= 'Z') {
        column = column * 26 + static_cast<size_t>(value.front() - 'A' + 1);
        if (column > Sheet::kMaxColumns) Invalid("cell column exceeds Excel limits");
        value.remove_prefix(1);
    }
    if (column == 0 || value.empty()) Invalid("invalid cell address");
    const size_t row = ParseIndex(value);
    if (row == 0 || row > Sheet::kMaxRows) Invalid("cell row exceeds Excel limits");
    return {row - 1, column - 1};
}

std::string FormatAddress(CellAddress address) {
    std::string column;
    for (size_t index = address.column + 1; index > 0; index = (index - 1) / 26) {
        column.insert(column.begin(), static_cast<char>('A' + (index - 1) % 26));
    }
    return column + std::to_string(address.row + 1);
}

// Excel escapes some characters as _xHHHH_ using UTF-16 code units.
constexpr unsigned kNoEscape = 0x10000;

unsigned EscapedUnit(std::string_view text) {
    if (text.size() < 7 || text[0] != '_' || text[1] != 'x' || text[6] != '_') return kNoEscape;
    unsigned unit = 0;
    const auto end = text.data() + 6;
    const auto result = std::from_chars(text.data() + 2, end, unit, 16);
    return result.ec == std::errc{} && result.ptr == end ? unit : kNoEscape;
}

void AppendUtf8(std::string& output, unsigned value) {
    if (value <= 0x7F) {
        output += static_cast<char>(value);
        return;
    }
    if (value <= 0x7FF) {
        output += static_cast<char>(0xC0 | (value >> 6));
    } else {
        if (value <= 0xFFFF) {
            output += static_cast<char>(0xE0 | (value >> 12));
        } else {
            output += static_cast<char>(0xF0 | (value >> 18));
            output += static_cast<char>(0x80 | ((value >> 12) & 0x3F));
        }
        output += static_cast<char>(0x80 | ((value >> 6) & 0x3F));
    }
    output += static_cast<char>(0x80 | (value & 0x3F));
}

std::string DecodeText(std::string_view text) {
    std::string decoded;
    while (!text.empty()) {
        unsigned unit = EscapedUnit(text);
        if (unit == kNoEscape) {
            decoded += text.front();
            text.remove_prefix(1);
            continue;
        }
        text.remove_prefix(7);
        if (unit >= 0xD800 && unit <= 0xDBFF) {
            const unsigned low = EscapedUnit(text);
            if (low >= 0xDC00 && low <= 0xDFFF) {
                unit = 0x10000 + ((unit - 0xD800) << 10) + (low - 0xDC00);
                text.remove_prefix(7);
            } else {
                unit = 0xFFFD;
            }
        } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
            unit = 0xFFFD;
        }
        AppendUtf8(decoded, unit);
    }
    return decoded;
}

std::string EncodeText(std::string_view text) {
    constexpr char hex[] = "0123456789ABCDEF";
    std::string encoded;
    size_t units = 0;
    while (!text.empty()) {
        ++units;
        const auto first = static_cast<unsigned char>(text.front());
        if (EscapedUnit(text) != kNoEscape) {
            encoded += "_x005F_";
            text.remove_prefix(1);
            continue;
        }
        if (first < 0x80) {
            if (first < 0x20 && first != '\t' && first != '\n') {
                encoded += "_x00";
                encoded += hex[first >> 4];
                encoded += hex[first & 0xF];
                encoded += '_';
            } else {
                encoded += text.front();
            }
            text.remove_prefix(1);
            continue;
        }
        const unsigned length = first < 0xE0 ? 2 : first < 0xF0 ? 3 : 4;
        unsigned value = first & (0x7F >> length);
        if (first < 0xC2 || first > 0xF4 || text.size() < length) {
            throw std::runtime_error("Excel requires valid UTF-8 text.");
        }
        for (unsigned index = 1; index < length; ++index) {
            const auto next = static_cast<unsigned char>(text[index]);
            if ((next & 0xC0) != 0x80) throw std::runtime_error("Excel requires valid UTF-8 text.");
            value = (value << 6) | (next & 0x3F);
        }
        if ((length == 3 && value < 0x800) || (length == 4 && value < 0x10000) ||
            (value >= 0xD800 && value <= 0xDFFF) || value > 0x10FFFF) {
            throw std::runtime_error("Excel requires valid UTF-8 text.");
        }
        if (value == 0xFFFE || value == 0xFFFF) {
            encoded += value == 0xFFFE ? "_xFFFE_" : "_xFFFF_";
        } else {
            encoded.append(text.substr(0, length));
        }
        text.remove_prefix(length);
        if (value > 0xFFFF) ++units;
    }
    if (units > 32767) throw std::runtime_error("Cell text exceeds Excel's 32,767 character limit.");
    return encoded;
}

std::string ReadString(pugi::xml_node container) {
    std::string text;
    for (const auto child : container.children()) {
        const auto name = LocalName(child.name());
        if (name == "t") text += DecodeText(child.child_value());
        if (name == "r") text += DecodeText(Child(child, "t").child_value());
    }
    return text;
}

Cell ReadCell(pugi::xml_node node, const std::vector<std::string>& strings) {
    using Kind = Cell::Kind;
    const std::string_view type = node.attribute("t").value();
    const std::string_view value = Child(node, "v").child_value();
    if (type == "inlineStr") return {ReadString(Child(node, "is"))};
    if (value.empty()) return {};
    if (type == "s") {
        const auto index = ParseIndex(value);
        if (index >= strings.size()) Invalid("shared string index out of range");
        return {strings[index]};
    }
    if (type == "str") return {DecodeText(value)};
    if (type == "b") return {value == "1" || value == "true" ? "TRUE" : "FALSE", Kind::Boolean};
    if (type == "e") return {std::string(value), Kind::Error};
    if (type == "d") return {std::string(value), Kind::Date};
    if (type.empty() || type == "n") return {std::string(value), Kind::Number};
    return {};
}

void AppendCell(pugi::xml_node row, CellAddress address, const Cell& cell) {
    using Kind = Cell::Kind;
    auto node = row.append_child("c");
    node.append_attribute("r") = FormatAddress(address).c_str();
    if (cell.kind == Kind::Text) {
        node.append_attribute("t") = "inlineStr";
        auto text = node.append_child("is").append_child("t");
        text.append_attribute("xml:space") = "preserve";
        text.text().set(EncodeText(cell.text).c_str());
        return;
    }
    const char* value = cell.text.c_str();
    switch (cell.kind) {
        case Kind::Boolean:
            node.append_attribute("t") = "b";
            value = cell.text == "TRUE" ? "1" : "0";
            break;
        case Kind::Error: node.append_attribute("t") = "e"; break;
        case Kind::Date: node.append_attribute("t") = "d"; break;
        case Kind::Number:
        case Kind::Text: break;
    }
    node.append_child("v").text().set(value);
}

struct XmlBuffer : pugi::xml_writer {
    std::string content;
    void write(const void* data, size_t size) override {
        content.append(static_cast<const char*>(data), size);
    }
};

void WritePart(archive* zip, const std::string& path, const pugi::xml_document& doc) {
    XmlBuffer xml;
    doc.save(xml, "", pugi::format_raw);
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), &archive_entry_free);
    if (!entry) throw std::runtime_error("Unable to create XLSX part.");
    archive_entry_set_pathname(entry.get(), path.c_str());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), static_cast<la_int64_t>(xml.content.size()));
    CheckArchive(archive_write_header(zip, entry.get()), zip, "Unable to write XLSX part header");
    const auto written = archive_write_data(zip, xml.content.data(), xml.content.size());
    if (written < 0 || static_cast<size_t>(written) != xml.content.size()) {
        throw std::runtime_error("Unable to write XLSX part " + path);
    }
    CheckArchive(archive_write_finish_entry(zip), zip, "Unable to finish XLSX part");
}

void AppendRelationship(pugi::xml_node root, const std::string& id, const char* type,
    const std::string& target) {
    auto link = root.append_child("Relationship");
    link.append_attribute("Id") = id.c_str();
    link.append_attribute("Type") = (std::string(kOfficeRelationships) + '/' + type).c_str();
    link.append_attribute("Target") = target.c_str();
}

void AppendContentType(pugi::xml_node root, const std::string& path, const char* part) {
    auto entry = root.append_child("Override");
    entry.append_attribute("PartName") = ('/' + path).c_str();
    entry.append_attribute("ContentType") =
        (std::string("application/vnd.openxmlformats-officedocument.spreadsheetml.") + part + "+xml").c_str();
}

} // namespace

SpreadsheetSession XlsxCodec::Read(const std::filesystem::path& path) {
    // Keep the same file open across ZIP passes so an atomic replacement cannot mix versions.
    const auto closeFile = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE, decltype(closeFile)> file(OpenWorkbook(path), closeFile);
    if (!file) throw std::runtime_error("Unable to open XLSX.");
    const std::string rootRels = "_rels/.rels";
    const auto package = ReadParts(file.get(), {rootRels});
    const auto workbookPart = FindPart(ReadRelationships(package, rootRels, {}), "officeDocument");
    if (workbookPart.empty()) Invalid("missing workbook relationship");

    const auto workbookPath = std::filesystem::u8path(workbookPart);
    const auto workbookRels = (workbookPath.parent_path() / "_rels" / workbookPath.filename())
        .generic_u8string() + ".rels";
    const auto metadata = ReadParts(file.get(), {workbookPart, workbookRels});
    const auto relationships = ReadRelationships(metadata, workbookRels, workbookPath);

    pugi::xml_document workbookXml;
    const auto workbook = ParsePart(metadata, workbookPart, "workbook", workbookXml);
    std::set<std::string> wanted;
    std::vector<std::pair<std::string, std::string>> worksheets;
    bool hasSheets = false;
    for (const auto node : Child(workbook, "sheets").children()) {
        if (LocalName(node.name()) != "sheet") continue;
        hasSheets = true;
        auto id = node.attribute("r:id");
        if (!id) {
            for (const auto attribute : node.attributes()) {
                if (LocalName(attribute.name()) == "id") {
                    id = attribute;
                    break;
                }
            }
        }
        const auto relationship = relationships.find(id.value());
        if (relationship == relationships.end()) Invalid("missing worksheet relationship");
        if (relationship->second.type != "worksheet") continue;
        worksheets.emplace_back(DecodeText(node.attribute("name").value()), relationship->second.part);
        wanted.insert(relationship->second.part);
    }
    if (!hasSheets) Invalid("workbook has no sheets");
    if (worksheets.empty()) return {};
    const auto stringPart = FindPart(relationships, "sharedStrings");
    if (!stringPart.empty()) wanted.insert(stringPart);
    auto parts = ReadParts(file.get(), std::move(wanted));
    std::vector<std::string> strings;
    if (!stringPart.empty()) {
        pugi::xml_document doc;
        for (const auto item : ParsePart(parts, stringPart, "sst", doc).children()) {
            if (LocalName(item.name()) == "si") strings.push_back(ReadString(item));
        }
        parts.erase(stringPart);
    }

    std::vector<Sheet> sheets;
    sheets.reserve(worksheets.size());
    for (const auto& [name, part] : worksheets) {
        Sheet sheet;
        sheet.name = name;
        pugi::xml_document doc;
        const auto data = Child(ParsePart(parts, part, "worksheet", doc), "sheetData");
        size_t rowIndex = 0;
        for (const auto row : data.children()) {
            if (LocalName(row.name()) != "row") continue;
            if (const auto index = row.attribute("r")) {
                const auto number = ParseIndex(index.value());
                if (number == 0 || number > Sheet::kMaxRows) Invalid("row exceeds Excel limits");
                rowIndex = number - 1;
            }
            size_t columnIndex = 0;
            for (const auto node : row.children()) {
                if (LocalName(node.name()) != "c") continue;
                const auto ref = node.attribute("r");
                const auto address = ref ? ParseAddress(ref.value()) : CellAddress{rowIndex, columnIndex};
                auto cell = ReadCell(node, strings);
                if (!cell.text.empty()) sheet.SetValue(address, std::move(cell));
                columnIndex = address.column + 1;
            }
            ++rowIndex;
        }
        sheets.push_back(std::move(sheet));
    }
    return SpreadsheetSession(std::move(sheets));
}

void XlsxCodec::Write(const SpreadsheetSession& workbook, const std::filesystem::path& path) {
    std::unique_ptr<archive, decltype(&archive_write_free)> zip(archive_write_new(), &archive_write_free);
    if (!zip) throw std::runtime_error("Unable to create XLSX writer.");
    CheckArchive(archive_write_set_format_zip(zip.get()), zip.get(), "Unable to initialize XLSX writer");
#ifdef _WIN32
    const auto result = archive_write_open_filename_w(zip.get(), path.c_str());
#else
    const auto result = archive_write_open_filename(zip.get(), path.c_str());
#endif
    CheckArchive(result, zip.get(), "Unable to create XLSX");

    pugi::xml_document packageXml;
    auto package = packageXml.append_child("Relationships");
    package.append_attribute("xmlns") = kPackageRelationships;
    AppendRelationship(package, "rId1", "officeDocument", kWorkbookPath);
    WritePart(zip.get(), "_rels/.rels", packageXml);

    pugi::xml_document contentXml;
    auto content = contentXml.append_child("Types");
    content.append_attribute("xmlns") = "http://schemas.openxmlformats.org/package/2006/content-types";
    auto relType = content.append_child("Default");
    relType.append_attribute("Extension") = "rels";
    relType.append_attribute("ContentType") = "application/vnd.openxmlformats-package.relationships+xml";
    AppendContentType(content, kWorkbookPath, "sheet.main");

    pugi::xml_document workbookXml;
    auto book = workbookXml.append_child("workbook");
    book.append_attribute("xmlns") = kSheetNamespace;
    book.append_attribute("xmlns:r") = kOfficeRelationships;
    auto sheets = book.append_child("sheets");

    pugi::xml_document linksXml;
    auto links = linksXml.append_child("Relationships");
    links.append_attribute("xmlns") = kPackageRelationships;

    for (size_t index = 0; index < workbook.SheetCount(); ++index) {
        const auto& sheet = workbook.At(index);
        const auto number = std::to_string(index + 1);
        const auto id = "rId" + number;
        const auto part = "worksheets/sheet" + number + ".xml";
        auto node = sheets.append_child("sheet");
        node.append_attribute("name") = EncodeText(sheet.name).c_str();
        node.append_attribute("sheetId") = number.c_str();
        node.append_attribute("r:id") = id.c_str();
        AppendRelationship(links, id, "worksheet", part);
        AppendContentType(content, "xl/" + part, "worksheet");

        pugi::xml_document doc;
        auto worksheet = doc.append_child("worksheet");
        worksheet.append_attribute("xmlns") = kSheetNamespace;
        auto data = worksheet.append_child("sheetData");
        pugi::xml_node row;
        size_t rowIndex = Sheet::kMaxRows;
        for (const auto& [address, cell] : sheet.Cells()) {
            if (address.row != rowIndex) {
                rowIndex = address.row;
                row = data.append_child("row");
                row.append_attribute("r") = static_cast<unsigned>(rowIndex + 1);
            }
            AppendCell(row, address, cell);
        }
        WritePart(zip.get(), "xl/" + part, doc);
    }

    WritePart(zip.get(), "[Content_Types].xml", contentXml);
    WritePart(zip.get(), kWorkbookPath, workbookXml);
    WritePart(zip.get(), "xl/_rels/workbook.xml.rels", linksXml);
    CheckArchive(archive_write_close(zip.get()), zip.get(), "Unable to finish XLSX");
}

} // namespace textlt
