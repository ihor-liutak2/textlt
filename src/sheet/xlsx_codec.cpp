#include "sheet/xlsx_codec.hpp"
#include "sheet/xlsx_original.hpp"
#include "sheet/pivot_calculation.hpp"

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
#include "sheet/formulon_workbook.hpp"
#endif

#include <archive.h>
#include <archive_entry.h>
#include <pugixml.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cerrno>
#include <cstdio>
#include <iterator>
#include <map>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <tuple>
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
constexpr char kStylesPath[] = "xl/styles.xml";
constexpr char kLockedRangesExtension[] = "urn:textlt:spreadsheet:locked-ranges";
// SpreadsheetML reserves indexed color 65 for the system background.
constexpr unsigned kSystemBackgroundColor = 65;
constexpr std::array<const char*, 4> kBorderSideNames{"left", "right", "top", "bottom"};

struct CellStyle {
    NumberFormat number;
    CellLayout layout;

    bool operator<(const CellStyle& other) const {
        return std::tie(number, layout.wrap, layout.hidden_borders) <
            std::tie(other.number, other.layout.wrap, other.layout.hidden_borders);
    }
};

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

struct XlsxInput {
    std::FILE* file = nullptr;
    const std::vector<uint8_t>* bytes = nullptr;
};

Parts ReadParts(const XlsxInput& input, std::set<std::string> wanted, bool all = false) {
    std::unique_ptr<archive, decltype(&archive_read_free)> zip(archive_read_new(), &archive_read_free);
    if (!zip) throw std::runtime_error("Unable to create XLSX reader.");
    CheckArchive(archive_read_support_format_zip_seekable(zip.get()), zip.get(), "Unable to initialize XLSX reader");
    const auto status = input.file ? archive_read_open_fd(zip.get(), RewindWorkbook(input.file), 10240)
        : archive_read_open_memory(zip.get(), input.bytes->data(), input.bytes->size());
    CheckArchive(status, zip.get(), "Unable to open XLSX");
    Parts parts;
    archive_entry* entry = nullptr;
    while (all || !wanted.empty()) {
        const int status = archive_read_next_header(zip.get(), &entry);
        if (status == ARCHIVE_EOF) break;
        CheckArchive(status, zip.get(), "Unable to read XLSX directory");
        const auto* name = archive_entry_pathname_utf8(entry);
        if (!name || (all ? archive_entry_filetype(entry) == AE_IFDIR : wanted.erase(name) == 0)) continue;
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

std::string QualifiedChild(pugi::xml_node parent, const char* name) {
    const std::string_view tag = parent.name();
    const auto colon = tag.find(':');
    return colon == tag.npos ? name : std::string(tag.substr(0, colon + 1)) + name;
}

void QualifyNewCells(pugi::xml_node node, std::string_view prefix) {
    if (prefix.empty()) return;
    node.set_name((std::string(prefix) + node.name()).c_str());
    for (const auto child : node.children()) {
        if (child.type() == pugi::node_element) QualifyNewCells(child, prefix);
    }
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
        const auto target = type == "officeDocument" || type == "worksheet" || type == "sharedStrings" || type == "styles" ||
            type == "pivotTable" || type == "pivotCacheDefinition" || type == "pivotCacheRecords"
            ? ResolveTarget(source, node.attribute("Target").value()) : std::string{};
        relationships.emplace(node.attribute("Id").value(), Relationship{std::string(type), target});
    }
    return relationships;
}

std::string_view RelationshipId(pugi::xml_node node) {
    for (const auto attribute : node.attributes()) {
        if (LocalName(attribute.name()) == "id") return attribute.value();
    }
    return {};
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

CellRange ParseRangeReference(std::string_view ref) {
    const auto separator = ref.find(':');
    const auto first = ParseAddress(ref.substr(0, separator));
    return {first, separator == ref.npos ? first : ParseAddress(ref.substr(separator + 1))};
}

std::string FormatRangeReference(const CellRange& range) {
    std::string ref = FormatAddress(range.First());
    if (!range.IsSingleCell()) ref += ':' + FormatAddress(range.Last());
    return ref;
}

void ReadLockedRanges(pugi::xml_node worksheet, Sheet& sheet) {
    for (const auto extension : Child(worksheet, "extLst").children()) {
        if (LocalName(extension.name()) != "ext" ||
            std::string_view(extension.attribute("uri").value()) != kLockedRangesExtension) continue;
        for (const auto node : Child(extension, "lockedRanges").children()) {
            if (LocalName(node.name()) != "range") continue;
            sheet.SetRangeLocked(ParseRangeReference(node.attribute("ref").value()), true);
        }
    }
}

void WriteLockedRanges(pugi::xml_node worksheet, const Sheet& sheet) {
    if (sheet.LockedRanges().empty()) return;
    auto extension = worksheet.append_child("extLst").append_child("ext");
    extension.append_attribute("uri") = kLockedRangesExtension;
    auto ranges = extension.append_child("textlt:lockedRanges");
    ranges.append_attribute("xmlns:textlt") = kLockedRangesExtension;
    for (const auto& range : sheet.LockedRanges()) {
        ranges.append_child("textlt:range").append_attribute("ref") = FormatRangeReference(range).c_str();
    }
}

void WriteMergedRanges(pugi::xml_node worksheet, const Sheet& sheet) {
    if (sheet.MergedRanges().empty()) return;
    auto merges = worksheet.append_child("mergeCells");
    merges.append_attribute("count") = static_cast<unsigned>(sheet.MergedRanges().size());
    for (const auto& range : sheet.MergedRanges()) {
        merges.append_child("mergeCell").append_attribute("ref") = FormatRangeReference(range).c_str();
    }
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

std::vector<CellStyle> ReadStyles(pugi::xml_node styles) {
    std::map<unsigned, std::string> custom;
    for (const auto node : Child(styles, "numFmts").children()) {
        if (LocalName(node.name()) == "numFmt") {
            custom.emplace(node.attribute("numFmtId").as_uint(), DecodeText(node.attribute("formatCode").value()));
        }
    }

    std::vector<CellLayout::HiddenBorders> borders;
    for (const auto border : Child(styles, "borders").children()) {
        if (LocalName(border.name()) != "border") continue;
        auto& hidden = borders.emplace_back();
        for (size_t side = 0; side < kBorderSideNames.size(); ++side) {
            const auto edge = Child(border, kBorderSideNames[side]);
            hidden[side] = std::string_view(edge.attribute("style").value()) == "thin" &&
                Child(edge, "color").attribute("indexed").as_uint() == kSystemBackgroundColor;
        }
    }

    std::vector<pugi::xml_node> parent_styles;
    for (const auto node : Child(styles, "cellStyleXfs").children()) {
        if (LocalName(node.name()) == "xf") parent_styles.push_back(node);
    }
    std::vector<CellStyle> formats;
    for (const auto node : Child(styles, "cellXfs").children()) {
        if (LocalName(node.name()) != "xf") continue;
        const auto parent_id = node.attribute("xfId").as_uint();
        const auto parent = parent_id < parent_styles.size() ? parent_styles[parent_id] : pugi::xml_node{};
        const auto id = node.attribute("numFmtId").as_uint(parent.attribute("numFmtId").as_uint());
        const auto match = custom.find(id);
        auto& style = formats.emplace_back();
        style.number = match == custom.end() ? NumberFormat{id, {}} : NumberFormat{0, match->second};
        const auto border = node.attribute("borderId").as_uint(parent.attribute("borderId").as_uint());
        if (border < borders.size()) style.layout.hidden_borders = borders[border];
        const auto alignment = Child(node, "alignment");
        style.layout.wrap = (alignment ? alignment : Child(parent, "alignment")).attribute("wrapText").as_bool();
    }
    return formats;
}

void AppendCell(pugi::xml_node row, CellAddress address, const Cell& cell, unsigned style) {
    using Kind = Cell::Kind;
    auto node = row.append_child("c");
    node.append_attribute("r") = FormatAddress(address).c_str();
    if (style != 0) node.append_attribute("s") = style;
    if (cell.text.empty()) return;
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

std::string SerializePart(const pugi::xml_document& doc) {
    XmlBuffer xml;
    doc.save(xml, "", pugi::format_raw);
    return std::move(xml.content);
}

void WritePart(archive* zip, const std::string& path, std::string_view bytes) {
    std::unique_ptr<archive_entry, decltype(&archive_entry_free)> entry(archive_entry_new(), &archive_entry_free);
    if (!entry) throw std::runtime_error("Unable to create XLSX part.");
    archive_entry_set_pathname(entry.get(), path.c_str());
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    archive_entry_set_size(entry.get(), static_cast<la_int64_t>(bytes.size()));
    CheckArchive(archive_write_header(zip, entry.get()), zip, "Unable to write XLSX part header");
    const auto written = archive_write_data(zip, bytes.data(), bytes.size());
    if (written < 0 || static_cast<size_t>(written) != bytes.size()) {
        throw std::runtime_error("Unable to write XLSX part " + path);
    }
    CheckArchive(archive_write_finish_entry(zip), zip, "Unable to finish XLSX part");
}

void WritePart(archive* zip, const std::string& path, const pugi::xml_document& doc) {
    WritePart(zip, path, SerializePart(doc));
}

void AppendRelationship(pugi::xml_node root, const std::string& id, const char* type,
    const std::string& target) {
    auto link = root.append_child(QualifiedChild(root, "Relationship").c_str());
    link.append_attribute("Id") = id.c_str();
    link.append_attribute("Type") = (std::string(kOfficeRelationships) + '/' + type).c_str();
    link.append_attribute("Target") = target.c_str();
}

void AppendContentType(pugi::xml_node root, const std::string& path, const char* part) {
    auto entry = root.append_child(QualifiedChild(root, "Override").c_str());
    entry.append_attribute("PartName") = ('/' + path).c_str();
    entry.append_attribute("ContentType") =
        (std::string("application/vnd.openxmlformats-officedocument.spreadsheetml.") + part + "+xml").c_str();
}

using StyleIndices = std::map<CellStyle, unsigned>;

StyleIndices CollectStyles(const SpreadsheetSession& workbook) {
    StyleIndices styles{{CellStyle{}, 0}};
    for (size_t index = 0; index < workbook.SheetCount(); ++index) {
        for (const auto& entry : workbook.At(index).Cells()) {
            styles.try_emplace(CellStyle{entry.second.format, entry.second.layout}, static_cast<unsigned>(styles.size()));
        }
    }
    return styles;
}

void AppendXf(pugi::xml_node parent, unsigned number_format, unsigned border, bool wrap, bool cell) {
    auto xf = parent.append_child("xf");
    xf.append_attribute("numFmtId") = number_format;
    xf.append_attribute("fontId") = 0;
    xf.append_attribute("fillId") = 0;
    xf.append_attribute("borderId") = border;
    if (cell) xf.append_attribute("xfId") = 0;
    if (number_format != 0) xf.append_attribute("applyNumberFormat") = 1;
    if (border != 0) xf.append_attribute("applyBorder") = 1;
    if (wrap) {
        xf.append_attribute("applyAlignment") = 1;
        xf.append_child("alignment").append_attribute("wrapText") = 1;
    }
}

void BuildStyles(pugi::xml_document& doc, const StyleIndices& styles) {
    std::vector<CellStyle> ordered(styles.size());
    std::map<NumberFormat, unsigned> custom_formats;
    std::map<CellLayout::HiddenBorders, unsigned> border_ids{{{}, 0}};
    std::vector<CellLayout::HiddenBorders> ordered_borders(1);
    unsigned next_custom = 164;
    for (const auto& [style, index] : styles) {
        ordered[index] = style;
        if (style.number.code.empty()) next_custom = std::max(next_custom, style.number.builtin + 1);
        else custom_formats.try_emplace(style.number, 0);
        const auto& hidden = style.layout.hidden_borders;
        if (border_ids.try_emplace(hidden, static_cast<unsigned>(ordered_borders.size())).second) {
            ordered_borders.push_back(hidden);
        }
    }

    auto root = doc.append_child("styleSheet");
    root.append_attribute("xmlns") = kSheetNamespace;
    if (!custom_formats.empty()) {
        auto number_formats = root.append_child("numFmts");
        number_formats.append_attribute("count") = static_cast<unsigned>(custom_formats.size());
        for (auto& [format, id] : custom_formats) {
            id = next_custom++;
            auto custom = number_formats.append_child("numFmt");
            custom.append_attribute("numFmtId") = id;
            custom.append_attribute("formatCode") = EncodeText(format.code).c_str();
        }
    }
    auto fonts = root.append_child("fonts");
    fonts.append_attribute("count") = 1;
    fonts.append_child("font");
    auto fills = root.append_child("fills");
    fills.append_attribute("count") = 2;
    fills.append_child("fill").append_child("patternFill").append_attribute("patternType") = "none";
    fills.append_child("fill").append_child("patternFill").append_attribute("patternType") = "gray125";
    auto borders = root.append_child("borders");
    borders.append_attribute("count") = static_cast<unsigned>(ordered_borders.size());
    for (const auto& hidden : ordered_borders) {
        auto border = borders.append_child("border");
        for (size_t side = 0; side < kBorderSideNames.size(); ++side) {
            auto edge = border.append_child(kBorderSideNames[side]);
            if (hidden[side]) {
                edge.append_attribute("style") = "thin";
                edge.append_child("color").append_attribute("indexed") = kSystemBackgroundColor;
            }
        }
    }
    auto bases = root.append_child("cellStyleXfs");
    bases.append_attribute("count") = 1;
    AppendXf(bases, 0, 0, false, false);
    auto cells = root.append_child("cellXfs");
    cells.append_attribute("count") = static_cast<unsigned>(ordered.size());
    for (const auto& style : ordered) {
        const auto& format = style.number;
        const unsigned id = format.code.empty() ? format.builtin : custom_formats.at(format);
        AppendXf(cells, id, border_ids.at(style.layout.hidden_borders), style.layout.wrap, true);
    }
    auto cell_styles = root.append_child("cellStyles");
    cell_styles.append_attribute("count") = 1;
    auto normal = cell_styles.append_child("cellStyle");
    normal.append_attribute("name") = "Normal";
    normal.append_attribute("xfId") = 0;
    normal.append_attribute("builtinId") = 0;
}

void WriteDimensions(pugi::xml_node worksheet, const Sheet& sheet) {
    auto defaults = worksheet.append_child("sheetFormatPr");
    defaults.append_attribute("defaultRowHeight") = sheet.row_heights.DefaultFileSize();
    if (sheet.has_default_column_width) {
        defaults.append_attribute("defaultColWidth") = sheet.column_widths.DefaultFileSize();
    }
    const auto& widths = sheet.column_widths.Overrides();
    if (widths.empty()) return;
    auto columns = worksheet.append_child("cols");
    for (auto first = widths.begin(); first != widths.end();) {
        auto after = std::next(first);
        size_t last = first->first;
        while (after != widths.end() && after->first == last + 1 && after->second == first->second) {
            last = after->first;
            ++after;
        }
        auto column = columns.append_child("col");
        column.append_attribute("min") = static_cast<unsigned>(first->first + 1);
        column.append_attribute("max") = static_cast<unsigned>(last + 1);
        column.append_attribute("width") = first->second;
        column.append_attribute("customWidth") = 1;
        first = after;
    }
}

void WriteSheetData(pugi::xml_node worksheet, const Sheet& sheet, const StyleIndices& styles) {
    auto data = worksheet.append_child("sheetData");
    const auto& heights = sheet.row_heights.Overrides();
    auto height = heights.begin();
    const auto& cells = sheet.Cells();
    auto cell = cells.begin();
    while (height != heights.end() || cell != cells.end()) {
        const size_t index = std::min(height == heights.end() ? Sheet::kMaxRows : height->first,
            cell == cells.end() ? Sheet::kMaxRows : cell->first.row);
        auto row = data.append_child("row");
        row.append_attribute("r") = static_cast<unsigned>(index + 1);
        if (height != heights.end() && height->first == index) {
            row.append_attribute("ht") = height->second;
            row.append_attribute("customHeight") = 1;
            ++height;
        }
        for (; cell != cells.end() && cell->first.row == index; ++cell) {
            const auto& value = cell->second;
            AppendCell(row, cell->first, value, styles.at({value.format, value.layout}));
        }
    }
}

std::string RelationshipsPath(const std::string& part) {
    const auto path = std::filesystem::u8path(part);
    return (path.parent_path() / "_rels" / path.filename()).generic_u8string() + ".rels";
}

std::map<std::string, Relationship> PartRelationships(const Parts& parts, const std::string& part) {
    const auto path = RelationshipsPath(part);
    if (!parts.count(path)) return {};
    return ReadRelationships(parts, path, std::filesystem::u8path(part));
}

pugi::xml_node NewRoot(pugi::xml_document& document, const char* name, const char* space) {
    auto root = document.append_child(name);
    root.append_attribute("xmlns") = space;
    return root;
}

pugi::xml_node RelationshipsRoot(const Parts& parts, const std::string& path, pugi::xml_document& document) {
    return parts.count(path) ? ParsePart(parts, path, "Relationships", document)
        : NewRoot(document, "Relationships", kPackageRelationships);
}

std::string AddPartLink(pugi::xml_node links, const char* type, const std::string& part) {
    const auto id = [&] {
        for (size_t index = 1;; ++index) {
            const auto candidate = "rId" + std::to_string(index);
            const auto children = links.children();
            if (std::none_of(children.begin(), children.end(), [&](pugi::xml_node node) {
                return node.attribute("Id").value() == candidate;
            })) return candidate;
        }
    }();
    AppendRelationship(links, id, type, "/" + part);
    return id;
}

pugi::xml_node Counted(pugi::xml_node root, const char* name, size_t count) {
    auto node = root.append_child(name);
    node.append_attribute("count") = static_cast<unsigned>(count);
    return node;
}

std::optional<Cell> ReadCacheItem(pugi::xml_node item) {
    if (!item) return {};
    const auto tag = LocalName(item.name());
    auto value = DecodeText(item.attribute("v").value());
    if (tag == "m") return Cell{};
    if (tag == "s") return Cell{std::move(value)};
    if (tag == "n") return Cell{std::move(value), Cell::Kind::Number};
    if (tag == "d") return Cell{std::move(value), Cell::Kind::Date};
    if (tag == "e") return Cell{std::move(value), Cell::Kind::Error};
    if (tag == "b") return Cell{item.attribute("v").as_bool() ? "TRUE" : "FALSE", Cell::Kind::Boolean};
    return {};
}

void ReadPivots(SpreadsheetSession& book, const XlsxOriginal& original) {
    const auto& parts = original.parts;
    const auto book_links = PartRelationships(parts, original.workbook);
    pugi::xml_document book_doc;
    const auto workbook = ParsePart(parts, original.workbook, "workbook", book_doc);
    std::map<unsigned, std::string> caches;
    for (const auto node : Child(workbook, "pivotCaches").children()) {
        const auto found = book_links.find(std::string(RelationshipId(node)));
        if (found != book_links.end() && found->second.type == "pivotCacheDefinition") {
            caches.emplace(node.attribute("cacheId").as_uint(), found->second.part);
        }
    }
    const bool workbook_has_slicers = std::any_of(parts.begin(), parts.end(), [](const auto& part) {
        return part.first.find("/slicer") != std::string::npos || part.first.find("/timeline") != std::string::npos;
    });
    for (const auto& original_sheet : original.worksheets) {
        for (const auto& [id, link] : PartRelationships(parts, original_sheet.part)) {
            if (link.type != "pivotTable") continue;
            if (!parts.count(link.part)) Invalid("missing pivot table part " + link.part);
            pugi::xml_document pivot_doc;
            const auto root = ParsePart(parts, link.part, "pivotTableDefinition", pivot_doc);
            PivotTable pivot;
            pivot.part = link.part;
            pivot.name = DecodeText(root.attribute("name").value());
            pivot.fields.row_grand_totals = root.attribute("rowGrandTotals").as_bool(true);
            pivot.fields.column_grand_totals = root.attribute("colGrandTotals").as_bool(true);
            pivot.output_sheet = original_sheet.sheet.Id();
            const auto location = Child(root, "location");
            const auto output = ParsePivotRange(location.attribute("ref").value());
            if (!output) continue;
            pivot.output = *output;
            const auto pages = Child(root, "pageFields");
            if (pages && output->First().row >= 2) {
                auto top = output->First();
                const auto page_rows = std::max(1u, location.attribute("rowPageCount").as_uint());
                top.row -= std::min<size_t>(top.row, static_cast<size_t>(page_rows) + 1);
                pivot.output = {top, output->Last()};
            }
            pivot.editable = false;
            pivot.modified = false;
            auto data = Child(root, "dataFields");
            const auto cache_id = root.attribute("cacheId").as_uint();
            const auto cache_link = caches.find(cache_id);
            // Keep advanced layouts and features in their original package.
            const bool advanced = workbook_has_slicers || Child(root, "filters") || Child(root, "formats") ||
                Child(root, "conditionalFormats") || Child(root, "chartFormats") ||
                Child(root, "pivotHierarchies") || Child(root, "rowHierarchiesUsage") ||
                Child(root, "colHierarchiesUsage") ||
                std::string_view(root.attribute("dataOnRows").value()) == "1";
            const auto row = Child(root, "rowFields");
            const auto column = Child(root, "colFields");
            const auto one_field = [](pugi::xml_node fields) {
                return !fields || (fields.first_child() && !fields.first_child().next_sibling());
            };
            bool unsupported_field = false;
            for (const auto field : Child(root, "pivotFields").children()) {
                if (Child(field, "autoSortScope") || Child(field, "extLst") ||
                    field.attribute("showDataAs") || field.attribute("multipleItemSelectionAllowed")) {
                    unsupported_field = true;
                }
                if (LocalName(field.name()) == "pivotField" &&
                    field.attribute("axis") && std::string_view(field.attribute("axis").value()) != "axisPage") {
                    for (const auto item : Child(field, "items").children()) {
                        if (item.attribute("h").as_bool()) unsupported_field = true;
                    }
                }
            }
            if (cache_link != caches.end() && parts.count(cache_link->second)) {
                pugi::xml_document cache_doc;
                const auto cache = ParsePart(parts, cache_link->second, "pivotCacheDefinition", cache_doc);
                const auto source_type = Child(cache, "cacheSource");
                const auto source = Child(source_type, "worksheetSource");
                const auto source_range = ParsePivotRange(source.attribute("ref").value());
                const auto source_name = DecodeText(source.attribute("sheet").value());
                bool grouped = Child(cache, "calculatedItems") || Child(cache, "calculatedMembers");
                for (const auto field : Child(cache, "cacheFields").children()) {
                    if (Child(field, "fieldGroup") || field.attribute("formula")) grouped = true;
                }
                if (source_range && !source.attribute("name") &&
                    std::string_view(source_type.attribute("type").value()) == "worksheet") {
                    for (size_t index = 0; index < book.SheetCount(); ++index) {
                        if (book.At(index).name == source_name) pivot.source_sheet = book.At(index).Id();
                    }
                    pivot.source = *source_range;
                }
                if (pivot.source_sheet && !grouped && !advanced && !unsupported_field && data &&
                    one_field(data) && one_field(row) && one_field(column) && one_field(pages)) {
                    const auto field_index = [](pugi::xml_attribute value) -> std::optional<size_t> {
                        const int index = value.as_int(-1);
                        return index < 0 ? std::nullopt : std::optional<size_t>(index);
                    };
                    pivot.fields.rows = field_index(row.first_child().attribute("x"));
                    pivot.fields.columns = field_index(column.first_child().attribute("x"));
                    pivot.fields.filter = field_index(pages.first_child().attribute("fld"));
                    const auto value = data.first_child();
                    const auto value_field = field_index(value.attribute("fld"));
                    const std::string_view summary = value.attribute("subtotal").as_string("sum");
                    bool summary_supported = false;
                    for (size_t index = 0; index < PivotSummaryCount(); ++index) {
                        const auto item = static_cast<PivotSummary>(index);
                        if (summary != PivotSummaryXml(item)) continue;
                        pivot.fields.summary = item;
                        summary_supported = true;
                    }
                    if (value_field) pivot.fields.values = *value_field;
                    const auto width = pivot.source.Last().column - pivot.source.First().column + 1;
                    const auto in_bounds = [width](std::optional<size_t> field) {
                        return !field || *field < width;
                    };
                    bool filter_supported = true;
                    if (pivot.fields.filter) {
                        const auto selected = field_index(pages.first_child().attribute("item"));
                        // In an Excel page field, item indexes the pivot field's item list.
                        if (selected && *selected < 1'000'000) {
                            size_t field_number = 0;
                            for (const auto field : Child(root, "pivotFields").children()) {
                                if (field_number++ != *pivot.fields.filter) continue;
                                size_t item_number = 0;
                                for (const auto item : Child(field, "items").children()) {
                                    if (item_number++ == *selected) pivot.fields.filter_item = field_index(item.attribute("x"));
                                }
                            }
                            if (pivot.fields.filter_item) {
                                auto field = Child(cache, "cacheFields").first_child();
                                for (size_t index = 0; field && index < *pivot.fields.filter; ++index) {
                                    field = field.next_sibling();
                                }
                                auto item = Child(field, "sharedItems").first_child();
                                for (size_t index = 0; item && index < *pivot.fields.filter_item; ++index) {
                                    item = item.next_sibling();
                                }
                                pivot.filter_value = ReadCacheItem(item);
                            }
                            filter_supported = pivot.filter_value.has_value();
                        }
                    }
                    pivot.editable = pivot.source_sheet && summary_supported && value_field && in_bounds(value_field) &&
                        in_bounds(pivot.fields.rows) && in_bounds(pivot.fields.columns) &&
                        in_bounds(pivot.fields.filter) && (pivot.fields.rows || pivot.fields.columns) &&
                        filter_supported && !value.attribute("showDataAs") &&
                        !(row && !pivot.fields.rows) && !(column && !pivot.fields.columns);
                }
            }
            book.pivots.push_back(std::move(pivot));
        }
    }
}

void WriteCacheItem(pugi::xml_node parent, const Cell& cell) {
    const auto append = [&](const char* tag, const char* value) {
        parent.append_child(tag).append_attribute("v") = value;
    };
    if (cell.text.empty()) {
        parent.append_child("m");
        return;
    }
    switch (cell.kind) {
    case Cell::Kind::Text: append("s", EncodeText(cell.text).c_str()); break;
    case Cell::Kind::Number: append("n", cell.text.c_str()); break;
    case Cell::Kind::Date: append("d", cell.text.c_str()); break;
    case Cell::Kind::Error: append("e", cell.text.c_str()); break;
    case Cell::Kind::Boolean: append("b", cell.text == "TRUE" ? "1" : "0"); break;
    }
}

void WritePivotCache(Parts& parts, pugi::xml_node content, const std::string& definition,
    const std::string& records, const PivotTable& pivot, const Sheet& source, const PivotResult& result) {
    pugi::xml_document doc;
    auto root = NewRoot(doc, "pivotCacheDefinition", kSheetNamespace);
    root.append_attribute("xmlns:r") = kOfficeRelationships;
    root.append_attribute("r:id") = "rId1";
    root.append_attribute("createdVersion") = 3;
    root.append_attribute("refreshedVersion") = 3;
    root.append_attribute("minRefreshableVersion") = 3;
    root.append_attribute("recordCount") = static_cast<unsigned>(result.records.size());
    auto cache_source = root.append_child("cacheSource");
    cache_source.append_attribute("type") = "worksheet";
    auto sheet_source = cache_source.append_child("worksheetSource");
    sheet_source.append_attribute("ref") = FormatRangeReference(pivot.source).c_str();
    sheet_source.append_attribute("sheet") = EncodeText(source.name).c_str();
    auto fields = Counted(root, "cacheFields", result.headers.size());
    for (size_t index = 0; index < result.headers.size(); ++index) {
        auto field = fields.append_child("cacheField");
        field.append_attribute("name") = EncodeText(result.headers[index]).c_str();
        const auto& values = result.items[index];
        const bool indexed = pivot.fields.rows == index || pivot.fields.columns == index ||
            pivot.fields.filter == index || pivot.fields.values != index;
        auto items = field.append_child("sharedItems");
        if (indexed) items.append_attribute("count") = static_cast<unsigned>(values.size());
        bool blank = false, string = false, number = false, date = false, other = false;
        for (const auto& cell : values) {
            if (cell.text.empty()) blank = true;
            else if (cell.kind == Cell::Kind::Text) string = true;
            else if (cell.kind == Cell::Kind::Number) number = true;
            else if (cell.kind == Cell::Kind::Date) date = true;
            else other = true;
            if (indexed) WriteCacheItem(items, cell);
        }
        items.append_attribute("containsBlank") = blank;
        items.append_attribute("containsString") = string;
        items.append_attribute("containsNumber") = number;
        items.append_attribute("containsDate") = date;
        items.append_attribute("containsNonDate") = string || number || blank || other;
        items.append_attribute("containsSemiMixedTypes") = blank || string || other;
        items.append_attribute("containsMixedTypes") = (string + number + date + other) > 1;
    }
    parts[definition] = SerializePart(doc);
    AppendContentType(content, definition, "pivotCacheDefinition");

    pugi::xml_document relationships;
    AppendRelationship(NewRoot(relationships, "Relationships", kPackageRelationships),
        "rId1", "pivotCacheRecords", "/" + records);
    parts[RelationshipsPath(definition)] = SerializePart(relationships);

    pugi::xml_document rows;
    auto root_rows = NewRoot(rows, "pivotCacheRecords", kSheetNamespace);
    root_rows.append_attribute("count") = static_cast<unsigned>(result.records.size());
    for (const auto& record : result.records) {
        auto row = root_rows.append_child("r");
        for (size_t index = 0; index < record.size(); ++index) {
            const auto item = record[index];
            if (pivot.fields.values == index && pivot.fields.rows != index && pivot.fields.columns != index &&
                pivot.fields.filter != index) {
                WriteCacheItem(row, result.items[index][item]);
            } else {
                row.append_child("x").append_attribute("v") = static_cast<unsigned>(item);
            }
        }
    }
    parts[records] = SerializePart(rows);
    AppendContentType(content, records, "pivotCacheRecords");
}

void AxisItems(pugi::xml_node root, const char* tag, const std::vector<size_t>& items,
    bool present, bool show_grand_total) {
    auto nodes = Counted(root, tag, present ? items.size() + show_grand_total : 1);
    if (present) {
        for (const auto item : items) {
            nodes.append_child("i").append_child("x").append_attribute("v") = static_cast<unsigned>(item);
        }
        if (show_grand_total) {
            auto grand = nodes.append_child("i");
            grand.append_attribute("t") = "grand";
            grand.append_child("x");
        }
    } else {
        nodes.append_child("i");
    }
}

std::string WritePivotDefinition(const PivotTable& pivot, const PivotResult& result, unsigned cache_id,
    pugi::xml_node previous) {
    pugi::xml_document doc;
    auto root = NewRoot(doc, "pivotTableDefinition", kSheetNamespace);
    root.append_attribute("name") = pivot.name.c_str();
    root.append_attribute("cacheId") = cache_id;
    root.append_attribute("dataCaption") = "Values";
    root.append_attribute("createdVersion") = 3;
    root.append_attribute("updatedVersion") = 3;
    root.append_attribute("minRefreshableVersion") = 3;
    root.append_attribute("useAutoFormatting") = true;
    auto location = root.append_child("location");
    auto start = pivot.output.First();
    start.row += result.filter_rows;
    location.append_attribute("ref") = FormatRangeReference({start, pivot.output.Last()}).c_str();
    const auto& fields = pivot.fields;
    if (!fields.row_grand_totals) root.append_attribute("rowGrandTotals") = false;
    if (!fields.column_grand_totals) root.append_attribute("colGrandTotals") = false;
    location.append_attribute("firstHeaderRow") = 1;
    location.append_attribute("firstDataRow") = fields.columns ? 2 : 1;
    location.append_attribute("firstDataCol") = 1;
    if (fields.filter) {
        location.append_attribute("rowPageCount") = 1;
        location.append_attribute("colPageCount") = 1;
    }
    auto pivot_fields = Counted(root, "pivotFields", result.headers.size());
    for (size_t index = 0; index < result.headers.size(); ++index) {
        auto field = pivot_fields.append_child("pivotField");
        const char* axis = fields.rows == index ? "axisRow" :
            fields.columns == index ? "axisCol" : fields.filter == index ? "axisPage" : nullptr;
        if (axis) field.append_attribute("axis") = axis;
        if (fields.values == index) field.append_attribute("dataField") = true;
        field.append_attribute("showAll") = false;
        if (!axis) continue;
        const auto count = result.items[index].size();
        auto items = Counted(field, "items", count + 1);
        for (size_t item = 0; item < count; ++item) {
            items.append_child("item").append_attribute("x") = static_cast<unsigned>(item);
        }
        items.append_child("item").append_attribute("t") = "default";
    }
    if (fields.rows) {
        Counted(root, "rowFields", 1).append_child("field").append_attribute("x") = static_cast<unsigned>(*fields.rows);
    }
    AxisItems(root, "rowItems", result.row_items, fields.rows.has_value(), fields.column_grand_totals);
    if (fields.columns) {
        Counted(root, "colFields", 1).append_child("field").append_attribute("x") = static_cast<unsigned>(*fields.columns);
    }
    AxisItems(root, "colItems", result.column_items, fields.columns.has_value(), fields.row_grand_totals);
    if (fields.filter) {
        auto page = Counted(root, "pageFields", 1).append_child("pageField");
        page.append_attribute("fld") = static_cast<unsigned>(*fields.filter);
        page.append_attribute("hier") = -1;
        if (fields.filter_item) page.append_attribute("item") = static_cast<unsigned>(*fields.filter_item);
    }
    auto data = Counted(root, "dataFields", 1).append_child("dataField");
    const auto& header = result.headers[fields.values];
    data.append_attribute("name") = EncodeText(std::string(PivotSummaryLabel(fields.summary)) + " of " + header).c_str();
    data.append_attribute("fld") = static_cast<unsigned>(fields.values);
    data.append_attribute("subtotal") = PivotSummaryXml(fields.summary);
    if (const auto existing_style = Child(previous, "pivotTableStyleInfo")) {
        auto style = root.append_child("pivotTableStyleInfo");
        for (const auto attribute : existing_style.attributes()) {
            if (std::string_view(attribute.name()).find(':') == std::string_view::npos) {
                style.append_attribute(attribute.name()) = attribute.value();
            }
        }
    } else if (!previous) {
        auto style = root.append_child("pivotTableStyleInfo");
        style.append_attribute("name") = "PivotStyleLight16";
        style.append_attribute("showRowHeaders") = true;
        style.append_attribute("showColHeaders") = true;
    }
    return SerializePart(doc);
}

void RemovePart(Parts& parts, pugi::xml_node content, const std::string& path) {
    for (auto item = content.first_child(); item;) {
        auto next = item.next_sibling();
        const std::string_view name = item.attribute("PartName").value();
        if (!name.empty() && ResolveTarget({}, name) == path) content.remove_child(item);
        item = next;
    }
    parts.erase(RelationshipsPath(path));
    parts.erase(path);
}

void PruneReplacedPivotCaches(Parts& parts, const std::string& workbook_part, pugi::xml_node caches,
    pugi::xml_node links, pugi::xml_node content, std::set<unsigned> replaced) {
    if (replaced.empty()) return;
    std::set<std::string> scanned_tables;
    const auto keep_table_cache = [&](const std::string& path) {
        if (!parts.count(path) || !scanned_tables.insert(path).second) return;
        pugi::xml_document doc;
        const auto table = ParsePart(parts, path, "pivotTableDefinition", doc);
        if (const auto id = table.attribute("cacheId")) replaced.erase(id.as_uint());
    };
    for (const auto item : content.children()) {
        const std::string_view type = item.attribute("ContentType").value();
        if (type != "application/vnd.openxmlformats-officedocument.spreadsheetml.pivotTable+xml") continue;
        const std::string_view part_name = item.attribute("PartName").value();
        if (!part_name.empty()) keep_table_cache(ResolveTarget({}, part_name));
    }
    if (replaced.empty()) return;

    // Cache relationships can be shared by sheets and workbook extensions.
    const auto workbook_rels = RelationshipsPath(workbook_part);
    std::map<std::string, size_t> references;
    for (const auto& part : parts) {
        const auto& path = part.first;
        const auto rel_path = std::filesystem::u8path(path);
        const auto filename = rel_path.filename().generic_u8string();
        if (path == workbook_rels || filename.size() < 5 ||
            filename.compare(filename.size() - 5, 5, ".rels") != 0 ||
            rel_path.parent_path().filename() != "_rels") continue;
        const auto source = rel_path.parent_path().parent_path() /
            std::filesystem::u8path(filename.substr(0, filename.size() - 5));
        for (const auto& [id, link] : ReadRelationships(parts, path, source)) {
            if (link.type == "pivotTable") keep_table_cache(link.part);
            else if (link.type == "pivotCacheDefinition" || link.type == "pivotCacheRecords") {
                ++references[link.part];
            }
        }
    }

    std::set<std::string> retired_records;
    for (auto entry = caches.first_child(); entry;) {
        auto next = entry.next_sibling();
        if (replaced.count(entry.attribute("cacheId").as_uint())) {
            const auto id = std::string(RelationshipId(entry));
            auto link = links.find_child_by_attribute("Id", id.c_str());
            if (link) {
                const auto target = ResolveTarget(std::filesystem::u8path(workbook_part), link.attribute("Target").value());
                const auto other_link = std::any_of(links.begin(), links.end(), [&](pugi::xml_node other) {
                    const std::string_view type = other.attribute("Type").value();
                    return other != link && type.substr(type.rfind('/') + 1) == "pivotCacheDefinition" &&
                        std::string_view(other.attribute("TargetMode").value()) != "External" &&
                        ResolveTarget(std::filesystem::u8path(workbook_part), other.attribute("Target").value()) == target;
                });
                if (!references[target] && !other_link) {
                    for (const auto& [id, outgoing] : PartRelationships(parts, target)) {
                        if (outgoing.type == "pivotCacheRecords") {
                            --references[outgoing.part];
                            retired_records.insert(outgoing.part);
                        }
                    }
                    RemovePart(parts, content, target);
                    links.remove_child(link);
                    caches.remove_child(entry);
                }
            }
        }
        entry = next;
    }
    for (const auto& part : retired_records) {
        if (!references[part]) RemovePart(parts, content, part);
    }
}

void WritePivots(Parts& parts, const std::string& workbook_part, pugi::xml_node workbook_node, pugi::xml_node links,
    pugi::xml_node content, const SpreadsheetSession& workbook,
    const std::map<uint64_t, std::string>& sheet_parts) {
    auto caches = Child(workbook_node, "pivotCaches");
    unsigned cache_id = 0;
    std::set<unsigned> replaced;
    for (const auto node : caches.children()) cache_id = std::max(cache_id, node.attribute("cacheId").as_uint());
    for (const auto& pivot : workbook.pivots) {
        if (!pivot.modified) continue;
        const auto source_index = workbook.FindSheet(pivot.source_sheet);
        const auto sheet_part = sheet_parts.find(pivot.output_sheet);
        if (!source_index || sheet_part == sheet_parts.end()) throw std::runtime_error("A pivot worksheet is missing.");
        const auto& source = workbook.At(*source_index);
        const auto& result = *pivot.cache;
        std::string definition, records, table;
        do {
            if (cache_id == std::numeric_limits<unsigned>::max()) Invalid("pivot cache ID limit");
            const auto suffix = std::to_string(++cache_id) + ".xml";
            definition = "xl/pivotCache/pivotCacheDefinition" + suffix;
            records = "xl/pivotCache/pivotCacheRecords" + suffix;
            table = "xl/pivotTables/pivotTable" + suffix;
        } while (parts.count(definition) || parts.count(records) || parts.count(table));
        if (!caches) {
            auto before = Child(workbook_node, "extLst");
            for (const auto element : {"smartTagPr", "smartTagTypes", "webPublishing", "fileRecoveryPr", "webPublishObjects"}) {
                if (auto node = Child(workbook_node, element)) { before = node; break; }
            }
            const auto tag = QualifiedChild(workbook_node, "pivotCaches");
            caches = before ? workbook_node.insert_child_before(tag.c_str(), before)
                : workbook_node.append_child(tag.c_str());
        }
        auto cache = caches.append_child(QualifiedChild(caches, "pivotCache").c_str());
        cache.append_attribute("cacheId") = cache_id;
        cache.append_attribute("xmlns:r") = kOfficeRelationships;
        cache.append_attribute("r:id") = AddPartLink(links, "pivotCacheDefinition", definition).c_str();
        WritePivotCache(parts, content, definition, records, pivot, source, result);

        pugi::xml_document previous;
        if (!pivot.part.empty()) {
            table = pivot.part;
            const auto old = ParsePart(parts, table, "pivotTableDefinition", previous);
            if (const auto id = old.attribute("cacheId")) replaced.insert(id.as_uint());
        } else {
            AppendContentType(content, table, "pivotTable");
            const auto rel_path = RelationshipsPath(sheet_part->second);
            pugi::xml_document sheet_rels;
            auto sheet_links = RelationshipsRoot(parts, rel_path, sheet_rels);
            AddPartLink(sheet_links, "pivotTable", table);
            parts[rel_path] = SerializePart(sheet_rels);
        }
        parts[table] = WritePivotDefinition(pivot, result, cache_id, previous.document_element());
        const auto rel_path = RelationshipsPath(table);
        pugi::xml_document table_rels;
        auto table_links = RelationshipsRoot(parts, rel_path, table_rels);
        bool found = false;
        for (auto rel : table_links.children()) {
            const std::string_view type = rel.attribute("Type").value();
            if (type.substr(type.rfind('/') + 1) != "pivotCacheDefinition") continue;
            rel.attribute("Target") = ("/" + definition).c_str();
            found = true;
        }
        if (!found) AddPartLink(table_links, "pivotCacheDefinition", definition);
        parts[rel_path] = SerializePart(table_rels);
    }
    PruneReplacedPivotCaches(parts, workbook_part, caches, links, content, std::move(replaced));
}

bool SameCell(const Cell& first, const Cell& second) {
    return first.text == second.text && first.kind == second.kind &&
        first.format == second.format && first.layout == second.layout;
}

bool SameRanges(const std::vector<CellRange>& first, const std::vector<CellRange>& second) {
    return first.size() == second.size() &&
        std::equal(first.begin(), first.end(), second.begin(), [](const CellRange& a, const CellRange& b) {
            return a.First() == b.First() && a.Last() == b.Last();
        });
}

void PatchSheet(Parts& parts, const XlsxOriginal::Worksheet& original, const Sheet& current,
    const StyleIndices& styles) {
    const auto& previous = original.sheet;
    std::map<CellAddress, Cell> changed;
    for (const auto& [address, cell] : current.Cells()) {
        if (!SameCell(cell, previous.CellAt(address))) changed.emplace(address, cell);
    }
    for (const auto& [address, cell] : previous.Cells()) {
        if (!current.Cells().count(address)) changed.emplace(address, Cell{});
    }
    if (changed.empty()) return;

    pugi::xml_document doc;
    auto root = ParsePart(parts, original.part, "worksheet", doc);
    auto data = Child(root, "sheetData");
    if (!data) Invalid("worksheet has no sheet data");
    std::map<size_t, pugi::xml_node> rows;
    std::map<CellAddress, pugi::xml_node> cells;
    size_t row_index = 0;
    for (auto row : data.children()) {
        if (LocalName(row.name()) != "row") continue;
        if (const auto number = row.attribute("r")) row_index = ParseIndex(number.value()) - 1;
        else row.append_attribute("r") = static_cast<unsigned>(row_index + 1);
        rows.emplace(row_index, row);
        size_t column_index = 0;
        for (auto node : row.children()) {
            if (LocalName(node.name()) != "c") continue;
            const auto ref = node.attribute("r");
            const auto address = ref ? ParseAddress(ref.value()) : CellAddress{row_index, column_index};
            if (!ref) node.append_attribute("r") = FormatAddress(address).c_str();
            cells.emplace(address, node);
            column_index = address.column + 1;
        }
        ++row_index;
    }

    pugi::xml_document scratch;
    auto scratch_row = scratch.append_child("row");
    const std::string_view root_name = root.name();
    const auto colon = root_name.find(':');
    const auto prefix = colon == root_name.npos ? std::string_view{} : root_name.substr(0, colon + 1);
    for (const auto& [address, cell] : changed) {
        const auto old_node = cells.find(address);
        const auto& old_value = previous.CellAt(address);
        const auto current_style = CellStyle{cell.format, cell.layout};
        unsigned style = 0;
        if (old_node != cells.end() && cell.format == old_value.format && cell.layout == old_value.layout) {
            style = old_node->second.attribute("s").as_uint();
        } else {
            const auto found_style = styles.find(current_style);
            if (found_style == styles.end()) {
                throw std::runtime_error("This Excel pivot workbook cannot safely save the new cell format.");
            }
            style = found_style->second;
        }
        auto row_entry = rows.lower_bound(address.row);
        if (row_entry == rows.end() || row_entry->first != address.row) {
            const auto tag = QualifiedChild(data, "row");
            auto row = row_entry == rows.end() ? data.append_child(tag.c_str())
                : data.insert_child_before(tag.c_str(), row_entry->second);
            row.append_attribute("r") = static_cast<unsigned>(address.row + 1);
            row_entry = rows.emplace_hint(row_entry, address.row, row);
        }
        auto row = row_entry->second;
        if (cell.text.empty() && !style && !cell.format.IsGeneral()) {
            throw std::runtime_error("The workbook cannot preserve this formatted empty cell.");
        }
        if (cell.text.empty() && !style && cell.format.IsGeneral() && cell.layout.IsDefault()) {
            if (old_node != cells.end()) {
                auto original_node = old_node->second;
                if (Child(original_node, "f")) {
                    throw std::runtime_error("Use Excel to remove a formula in this pivot workbook.");
                }
                row.remove_child(original_node);
            }
            continue;
        }

        AppendCell(scratch_row, address, cell, style);
        const auto new_cell = scratch_row.last_child();
        QualifyNewCells(new_cell, prefix);
        if (old_node != cells.end()) {
            auto original_node = old_node->second;
            const bool same_value = cell.text == old_value.text && cell.kind == old_value.kind;
            if (!same_value && Child(original_node, "f")) {
                throw std::runtime_error("Use Excel to replace a formula in this pivot workbook.");
            }
            if (same_value) {
                auto attribute = original_node.attribute("s");
                if (!attribute) attribute = original_node.append_attribute("s");
                attribute = style;
            } else {
                row.insert_copy_before(new_cell, original_node);
                row.remove_child(original_node);
            }
        } else {
            auto next = cells.upper_bound(address);
            if (next != cells.end() && next->first.row == address.row) row.insert_copy_before(new_cell, next->second);
            else if (auto extensions = Child(row, "extLst")) row.insert_copy_before(new_cell, extensions);
            else row.append_copy(new_cell);
        }
        scratch_row.remove_child(new_cell);
    }
    // The dimension is optional and can be derived from sheetData by Excel.
    root.remove_child(Child(root, "dimension"));
    parts[original.part] = SerializePart(doc);
}

StyleIndices PreserveStyles(Parts& parts, const std::string& workbook_part, pugi::xml_node links,
    pugi::xml_node content, const SpreadsheetSession& workbook) {
    const auto wanted = CollectStyles(workbook);
    auto part = FindPart(PartRelationships(parts, workbook_part), "styles");
    if (part.empty()) {
        if (wanted.size() == 1) return wanted;
        part = kStylesPath;
        for (size_t number = 1; parts.count(part); ++number) {
            part = "xl/textltStyles" + std::to_string(number) + ".xml";
        }
        pugi::xml_document doc;
        BuildStyles(doc, wanted);
        parts[part] = SerializePart(doc);
        AddPartLink(links, "styles", part);
        AppendContentType(content, part, "styles");
        return wanted;
    }

    pugi::xml_document doc;
    auto root = ParsePart(parts, part, "styleSheet", doc);
    const auto definitions = ReadStyles(root);
    StyleIndices styles{{CellStyle{}, 0}};
    for (size_t index = 0; index < definitions.size(); ++index) {
        styles.try_emplace(definitions[index], static_cast<unsigned>(index));
    }
    if (std::all_of(wanted.begin(), wanted.end(), [&](const auto& entry) { return styles.count(entry.first); })) {
        return styles;
    }
    auto borders = Child(root, "borders");
    auto xfs = Child(root, "cellXfs");
    if (!borders || !xfs || definitions.empty()) {
        throw std::runtime_error("This Excel stylesheet cannot safely accept new cell formats.");
    }

    const std::string_view root_name = root.name();
    const auto colon = root_name.find(':');
    const auto prefix = colon == root_name.npos ? std::string_view{} : root_name.substr(0, colon + 1);
    const auto set_count = [](pugi::xml_node parent, unsigned count) {
        auto attribute = parent.attribute("count");
        if (!attribute) attribute = parent.append_attribute("count");
        attribute = count;
    };
    auto formats = Child(root, "numFmts");
    std::map<std::string, unsigned> format_ids;
    unsigned custom_id = 163;
    for (const auto format : formats.children()) {
        const auto number = format.attribute("numFmtId").as_uint();
        custom_id = std::max(custom_id, number);
        format_ids.emplace(DecodeText(format.attribute("formatCode").value()), number);
    }
    for (const auto& [style, index] : wanted) {
        if (style.number.code.empty()) custom_id = std::max(custom_id, style.number.builtin);
    }

    unsigned xf_count = static_cast<unsigned>(definitions.size());
    unsigned border_count = static_cast<unsigned>(std::distance(borders.children().begin(), borders.children().end()));
    unsigned format_count = static_cast<unsigned>(std::distance(formats.children().begin(), formats.children().end()));
    std::map<CellLayout::HiddenBorders, unsigned> new_borders{{{}, 0}};
    for (const auto& [style, index] : wanted) {
        if (styles.count(style)) continue;
        unsigned format_id = style.number.builtin;
        if (!style.number.code.empty()) {
            const auto [found, added] = format_ids.try_emplace(style.number.code, 0);
            if (added) {
                if (custom_id == std::numeric_limits<unsigned>::max()) Invalid("number format ID limit");
                found->second = ++custom_id;
                if (!formats) formats = root.prepend_child(QualifiedChild(root, "numFmts").c_str());
                auto node = formats.append_child(QualifiedChild(formats, "numFmt").c_str());
                node.append_attribute("numFmtId") = found->second;
                node.append_attribute("formatCode") = EncodeText(style.number.code).c_str();
                set_count(formats, ++format_count);
            }
            format_id = found->second;
        }
        const auto [border, added] = new_borders.try_emplace(style.layout.hidden_borders, border_count);
        if (added) {
            auto node = borders.append_child("border");
            for (size_t side = 0; side < kBorderSideNames.size(); ++side) {
                auto edge = node.append_child(kBorderSideNames[side]);
                if (!border->first[side]) continue;
                edge.append_attribute("style") = "thin";
                edge.append_child("color").append_attribute("indexed") = kSystemBackgroundColor;
            }
            QualifyNewCells(node, prefix);
            set_count(borders, ++border_count);
        }
        AppendXf(xfs, format_id, border->second, style.layout.wrap, true);
        QualifyNewCells(xfs.last_child(), prefix);
        styles.emplace(style, xf_count++);
    }
    set_count(xfs, xf_count);
    parts[part] = SerializePart(doc);
    return styles;
}

void SavePreservedWorkbook(archive* zip, const SpreadsheetSession& workbook) {
    const auto& original = *workbook.original_xlsx;
    auto parts = original.parts;
    pugi::xml_document book_doc, rel_doc, content_doc;
    const auto book = ParsePart(parts, original.workbook, "workbook", book_doc);
    const auto rel_path = RelationshipsPath(original.workbook);
    const auto links = ParsePart(parts, rel_path, "Relationships", rel_doc);
    const auto content = ParsePart(parts, "[Content_Types].xml", "Types", content_doc);
    const auto original_book = SerializePart(book_doc);
    const auto original_links = SerializePart(rel_doc);
    const auto original_types = SerializePart(content_doc);

    std::map<uint64_t, std::string> sheet_parts;
    auto book_sheets = Child(book, "sheets");
    const auto styles = PreserveStyles(parts, original.workbook, links, content, workbook);

    unsigned max_sheet_id = 0;
    for (const auto node : book_sheets.children()) {
        max_sheet_id = std::max(max_sheet_id, node.attribute("sheetId").as_uint());
    }
    for (size_t index = 0; index < workbook.SheetCount(); ++index) {
        const auto& sheet = workbook.At(index);
        if (index < original.worksheets.size()) {
            const auto& worksheet = original.worksheets[index];
            sheet_parts.emplace(sheet.Id(), worksheet.part);
            PatchSheet(parts, worksheet, sheet, styles);
            continue;
        }
        std::string part;
        do {
            if (max_sheet_id == std::numeric_limits<unsigned>::max()) Invalid("sheet ID limit");
            part = "xl/worksheets/textltSheet" + std::to_string(++max_sheet_id) + ".xml";
        } while (parts.count(part));
        const auto tag = QualifiedChild(book_sheets, "sheet");
        auto node = book_sheets.append_child(tag.c_str());
        node.append_attribute("name") = EncodeText(sheet.name).c_str();
        node.append_attribute("sheetId") = max_sheet_id;
        node.append_attribute("xmlns:r") = kOfficeRelationships;
        node.append_attribute("r:id") = AddPartLink(links, "worksheet", part).c_str();
        AppendContentType(content, part, "worksheet");
        pugi::xml_document doc;
        auto root = NewRoot(doc, "worksheet", kSheetNamespace);
        WriteDimensions(root, sheet);
        WriteSheetData(root, sheet, styles);
        WriteMergedRanges(root, sheet);
        WriteLockedRanges(root, sheet);
        parts[part] = SerializePart(doc);
        sheet_parts.emplace(sheet.Id(), part);
    }
    if (!workbook.pivots.empty()) WritePivots(parts, original.workbook, book, links, content, workbook, sheet_parts);
    const auto save_changed = [&](const std::string& path, const pugi::xml_document& document,
        const std::string& baseline) {
        auto updated = SerializePart(document);
        if (updated != baseline) parts[path] = std::move(updated);
    };
    save_changed(original.workbook, book_doc, original_book);
    save_changed(rel_path, rel_doc, original_links);
    save_changed("[Content_Types].xml", content_doc, original_types);
    for (const auto& [part, bytes] : parts) WritePart(zip, part, bytes);
}

SpreadsheetSession ReadWorkbook(const XlsxInput& input, const SpreadsheetSession* previous = nullptr) {
    const std::string rootRels = "_rels/.rels";
    const auto package = ReadParts(input, {rootRels});
    const auto workbookPart = FindPart(ReadRelationships(package, rootRels, {}), "officeDocument");
    if (workbookPart.empty()) Invalid("missing workbook relationship");

    const auto workbookPath = std::filesystem::u8path(workbookPart);
    const auto workbookRels = (workbookPath.parent_path() / "_rels" / workbookPath.filename())
        .generic_u8string() + ".rels";
    const auto metadata = ReadParts(input, {workbookPart, workbookRels});
    const auto relationships = ReadRelationships(metadata, workbookRels, workbookPath);

    pugi::xml_document workbookXml;
    const auto workbook = ParsePart(metadata, workbookPart, "workbook", workbookXml);
    std::set<std::string> wanted;
    std::vector<std::pair<std::string, std::string>> worksheets;
    bool hasSheets = false;
    for (const auto node : Child(workbook, "sheets").children()) {
        if (LocalName(node.name()) != "sheet") continue;
        hasSheets = true;
        const auto relationship = relationships.find(std::string(RelationshipId(node)));
        if (relationship == relationships.end()) Invalid("missing worksheet relationship");
        if (relationship->second.type != "worksheet") continue;
        worksheets.emplace_back(DecodeText(node.attribute("name").value()), relationship->second.part);
        wanted.insert(relationship->second.part);
    }
    if (!hasSheets) Invalid("workbook has no sheets");
    if (previous && previous->SheetCount() != worksheets.size()) {
        throw std::runtime_error("Formulon changed the worksheet list while refreshing a pivot.");
    }
    if (worksheets.empty()) return {};
    const bool date1904 = Child(workbook, "workbookPr").attribute("date1904").as_bool();
    const auto stylesPart = FindPart(relationships, "styles");
    if (!stylesPart.empty()) wanted.insert(stylesPart);
    const auto stringPart = FindPart(relationships, "sharedStrings");
    if (!stringPart.empty()) wanted.insert(stringPart);
    auto parts = ReadParts(input, std::move(wanted));
    std::vector<CellStyle> formats;
    if (!stylesPart.empty()) {
        pugi::xml_document doc;
        formats = ReadStyles(ParsePart(parts, stylesPart, "styleSheet", doc));
        parts.erase(stylesPart);
    }
    std::vector<std::string> strings;
    if (!stringPart.empty()) {
        pugi::xml_document doc;
        for (const auto item : ParsePart(parts, stringPart, "sst", doc).children()) {
            if (LocalName(item.name()) == "si") strings.push_back(ReadString(item));
        }
        parts.erase(stringPart);
    }

    std::vector<Sheet> sheets;
    std::vector<std::set<CellAddress>> formulas;
    sheets.reserve(worksheets.size());
    formulas.reserve(worksheets.size());
    for (const auto& [name, part] : worksheets) {
        Sheet sheet;
        auto& sheet_formulas = formulas.emplace_back();
        sheet.name = name;
        pugi::xml_document doc;
        const auto worksheet = ParsePart(parts, part, "worksheet", doc);
        const auto defaults = Child(worksheet, "sheetFormatPr");
        sheet.row_heights.SetDefaultFileSize(defaults.attribute("defaultRowHeight").as_double());
        sheet.has_default_column_width = static_cast<bool>(defaults.attribute("defaultColWidth"));
        sheet.column_widths.SetDefaultFileSize(defaults.attribute("defaultColWidth").as_double());
        for (const auto column : Child(worksheet, "cols").children()) {
            if (LocalName(column.name()) != "col") continue;
            const size_t first = column.attribute("min").as_uint();
            const auto last = std::min<size_t>(column.attribute("max").as_uint(), Sheet::kMaxColumns);
            const auto width = column.attribute("width").as_double();
            for (size_t index = first; index > 0 && index <= last; ++index) {
                sheet.column_widths.SetFileSize(index - 1, width);
            }
        }
        const auto data = Child(worksheet, "sheetData");
        size_t rowIndex = 0;
        for (const auto row : data.children()) {
            if (LocalName(row.name()) != "row") continue;
            if (const auto index = row.attribute("r")) {
                const auto number = ParseIndex(index.value());
                if (number == 0 || number > Sheet::kMaxRows) Invalid("row exceeds Excel limits");
                rowIndex = number - 1;
            }
            if (rowIndex < Sheet::kMaxRows) sheet.row_heights.SetFileSize(rowIndex, row.attribute("ht").as_double());
            size_t columnIndex = 0;
            for (const auto node : row.children()) {
                if (LocalName(node.name()) != "c") continue;
                const auto ref = node.attribute("r");
                const auto address = ref ? ParseAddress(ref.value()) : CellAddress{rowIndex, columnIndex};
                if (Child(node, "f")) sheet_formulas.insert(address);
                auto cell = ReadCell(node, strings);
                const auto style = node.attribute("s").as_uint();
                if (style < formats.size()) {
                    cell.format = formats[style].number;
                    cell.layout = formats[style].layout;
                }
                if (!cell.text.empty() || !cell.format.IsGeneral() || !cell.layout.IsDefault()) {
                    sheet.LoadCell(address, std::move(cell));
                }
                columnIndex = address.column + 1;
            }
            ++rowIndex;
        }
        for (const auto range : Child(worksheet, "mergeCells").children()) {
            if (LocalName(range.name()) == "mergeCell") {
                sheet.LoadMergedRange(ParseRangeReference(range.attribute("ref").value()));
            }
        }
        ReadLockedRanges(worksheet, sheet);
        sheets.push_back(std::move(sheet));
    }
    SpreadsheetSession result(std::move(sheets), previous);
    result.date1904 = date1904;
    result.MarkSaved();
    auto original = std::make_shared<XlsxOriginal>();
    original->workbook = workbookPart;
    original->parts = ReadParts(input, {}, true);
    for (size_t index = 0; index < worksheets.size(); ++index) {
        original->worksheets.push_back({worksheets[index].second, result.At(index), std::move(formulas[index])});
    }
    original->contains_pivots = static_cast<bool>(Child(workbook, "pivotCaches"));
    ReadPivots(result, *original);
    original->contains_pivots = original->contains_pivots || !result.pivots.empty();
    result.original_xlsx = std::move(original);
    return result;
}

} // namespace

SpreadsheetSession XlsxCodec::Read(const std::filesystem::path& path) {
    // Keep the same file open across ZIP passes so an atomic replacement cannot mix versions.
    const auto closeFile = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE, decltype(closeFile)> file(OpenWorkbook(path), closeFile);
    if (!file) throw std::runtime_error("Unable to open XLSX.");
    return ReadWorkbook({file.get(), nullptr});
}

void XlsxCodec::ValidatePreservedWorkbook(const SpreadsheetSession& workbook) {
    if (!workbook.PreservesOriginalXlsx()) return;
    const auto& originals = workbook.original_xlsx->worksheets;
    if (workbook.SheetCount() < originals.size()) {
        throw std::runtime_error("This Excel pivot workbook cannot safely save worksheet deletion.");
    }
    for (size_t index = 0; index < originals.size(); ++index) {
        const auto& original = originals[index];
        const auto& previous = original.sheet;
        const auto& current = workbook.At(index);
        if (current.Id() != previous.Id() || current.name != previous.name) {
            throw std::runtime_error("Keep the original worksheets in their original order with their original names.");
        }
        if (!SameRanges(previous.MergedRanges(), current.MergedRanges()) ||
            !SameRanges(previous.LockedRanges(), current.LockedRanges()) ||
            previous.column_widths.Overrides() != current.column_widths.Overrides() ||
            previous.row_heights.Overrides() != current.row_heights.Overrides()) {
            throw std::runtime_error("This Excel pivot workbook cannot safely save sheet layout changes.");
        }

        for (const auto address : original.formulas) {
            const auto& former = previous.CellAt(address);
            const auto& newer = current.CellAt(address);
            if (former.text != newer.text || former.kind != newer.kind) {
                throw std::runtime_error("Use Excel to change a formula in this pivot workbook.");
            }
        }
    }
}

static void WriteWorkbook(archive* zip, const SpreadsheetSession& input) {
    std::optional<SpreadsheetSession> recovered;
    for (size_t index = 0; index < input.pivots.size(); ++index) {
        const auto& saved = input.pivots[index];
        if (!saved.modified || saved.cache) continue;
        if (!recovered) recovered = input;
        auto pivot = saved;
        const auto source = recovered->FindSheet(pivot.source_sheet);
        if (!source) throw std::runtime_error("A pivot source worksheet is missing.");
        const auto result = CalculatePivot(recovered->At(*source), pivot.source, pivot.fields);
        MaterializePivot(*recovered, pivot, result, index);
    }
    const auto& workbook = recovered ? *recovered : input;
    XlsxCodec::ValidatePreservedWorkbook(workbook);

    if (workbook.PreservesOriginalXlsx()) {
        SavePreservedWorkbook(zip, workbook);
        return;
    }

    pugi::xml_document packageXml;
    auto package = packageXml.append_child("Relationships");
    package.append_attribute("xmlns") = kPackageRelationships;
    AppendRelationship(package, "rId1", "officeDocument", kWorkbookPath);
    WritePart(zip, "_rels/.rels", packageXml);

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
    if (workbook.date1904) book.append_child("workbookPr").append_attribute("date1904") = 1;
    auto sheets = book.append_child("sheets");

    pugi::xml_document linksXml;
    auto links = linksXml.append_child("Relationships");
    links.append_attribute("xmlns") = kPackageRelationships;
    const auto styles = CollectStyles(workbook);
    if (styles.size() > 1) {
        AppendRelationship(links, "rIdStyles", "styles", "styles.xml");
        AppendContentType(content, kStylesPath, "styles");
        pugi::xml_document styles_doc;
        BuildStyles(styles_doc, styles);
        WritePart(zip, kStylesPath, styles_doc);
    }

    std::map<uint64_t, std::string> sheet_parts;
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
        sheet_parts.emplace(sheet.Id(), "xl/" + part);

        pugi::xml_document doc;
        auto worksheet = doc.append_child("worksheet");
        worksheet.append_attribute("xmlns") = kSheetNamespace;
        WriteDimensions(worksheet, sheet);
        WriteSheetData(worksheet, sheet, styles);
        WriteMergedRanges(worksheet, sheet);
        WriteLockedRanges(worksheet, sheet);
        WritePart(zip, "xl/" + part, doc);
    }

    Parts pivot_parts;
    WritePivots(pivot_parts, kWorkbookPath, book, links, content, workbook, sheet_parts);
    for (const auto& [part, bytes] : pivot_parts) WritePart(zip, part, bytes);
    WritePart(zip, "[Content_Types].xml", contentXml);
    WritePart(zip, kWorkbookPath, workbookXml);
    WritePart(zip, "xl/_rels/workbook.xml.rels", linksXml);
}

void XlsxCodec::Write(const SpreadsheetSession& input, const std::filesystem::path& path) {
    std::unique_ptr<archive, decltype(&archive_write_free)> zip(archive_write_new(), &archive_write_free);
    if (!zip) throw std::runtime_error("Unable to create XLSX writer.");
    CheckArchive(archive_write_set_format_zip(zip.get()), zip.get(), "Unable to initialize XLSX writer");
#ifdef _WIN32
    const auto result = archive_write_open_filename_w(zip.get(), path.c_str());
#else
    const auto result = archive_write_open_filename(zip.get(), path.c_str());
#endif
    CheckArchive(result, zip.get(), "Unable to create XLSX");

    WriteWorkbook(zip.get(), input);
    CheckArchive(archive_write_close(zip.get()), zip.get(), "Unable to finish XLSX");
}

#ifdef TEXTLT_ENABLE_SHEET_FORMULAS
struct NativePivot {
    FormulonWorkbook book;
    size_t sheet;
    size_t index;
};

static NativePivot OpenFormulonPivot(const SpreadsheetSession& workbook, size_t index) {
    const auto& pivot = workbook.pivots.at(index);
    const auto sheet = workbook.FindSheet(pivot.output_sheet);
    if (!sheet) throw std::runtime_error("The destination worksheet is missing.");

    std::vector<uint8_t> bytes;
    std::unique_ptr<archive, decltype(&archive_write_free)> zip(archive_write_new(), &archive_write_free);
    if (!zip) throw std::runtime_error("Unable to stage the workbook for Formulon.");
    CheckArchive(archive_write_set_format_zip(zip.get()), zip.get(), "Unable to initialize workbook staging");
    const auto append = [](archive* writer, void* context, const void* data, size_t size) -> la_ssize_t {
        try {
            auto& output = *static_cast<std::vector<uint8_t>*>(context);
            const auto begin = static_cast<const uint8_t*>(data);
            output.insert(output.end(), begin, begin + size);
            return static_cast<la_ssize_t>(size);
        } catch (const std::exception&) {
            archive_set_error(writer, ENOMEM, "Unable to buffer the workbook");
            return -1;
        }
    };
    CheckArchive(archive_write_open(zip.get(), &bytes, nullptr, append, nullptr), zip.get(),
        "Unable to open workbook staging");
    WriteWorkbook(zip.get(), workbook);
    CheckArchive(archive_write_close(zip.get()), zip.get(), "Unable to finish workbook staging");

    FormulonWorkbook native(bytes);
    const auto native_sheet = native.FindSheet(workbook.At(*sheet).name);
    if (!native_sheet) throw std::runtime_error("Formulon could not read the destination worksheet.");
    const auto native_pivot = native.FindPivot(*native_sheet, pivot.name);
    if (!native_pivot) throw std::runtime_error("Formulon could not read the selected pivot.");
    return {std::move(native), *native_sheet, *native_pivot};
}

template <typename Change>
static SpreadsheetSession ChangeFormulonPivot(const SpreadsheetSession& workbook, size_t index, Change change,
    bool refreshed_source = false) {
    const auto& pivot = workbook.pivots.at(index);
    const auto sheet = workbook.FindSheet(pivot.output_sheet);
    auto native = OpenFormulonPivot(workbook, index);
    change(native);
    const auto saved = native.book.SaveXlsx();
    auto refreshed = ReadWorkbook({nullptr, &saved}, &workbook);
    const auto stable_pivots = [](const SpreadsheetSession& session) {
        std::multiset<std::pair<uint64_t, std::string>> names;
        for (const auto& item : session.pivots) names.emplace(item.output_sheet, item.name);
        return names;
    };
    if (stable_pivots(refreshed) != stable_pivots(workbook)) {
        throw std::runtime_error("Saving the refreshed workbook would change its list of pivot tables.");
    }
    if (refreshed.date1904 != workbook.date1904) {
        throw std::runtime_error("Saving the refreshed workbook would change its date system.");
    }
    for (auto& report : refreshed.pivots) {
        if (refreshed_source && report.output_sheet == pivot.output_sheet && report.name == pivot.name) continue;
        const auto original = std::find_if(workbook.pivots.begin(), workbook.pivots.end(), [&](const auto& item) {
            return item.output_sheet == report.output_sheet && item.name == report.name;
        });
        if (original != workbook.pivots.end()) report.needs_refresh = original->needs_refresh;
    }
    for (size_t sheet_index = 0; sheet_index < workbook.SheetCount(); ++sheet_index) {
        const auto& before = workbook.At(sheet_index);
        auto& after = refreshed.At(sheet_index);
        if (!SameRanges(before.LockedRanges(), after.LockedRanges())) {
            throw std::runtime_error("Saving the refreshed workbook would change its locked ranges.");
        }
        const auto* original = workbook.original_xlsx ? workbook.original_xlsx->FindSheet(before.Id()) : nullptr;
        const auto* result = refreshed.original_xlsx->FindSheet(before.Id());
        if (original && (!result || original->formulas != result->formulas)) {
            throw std::runtime_error("Saving the refreshed workbook would change its formula cells.");
        }
        for (const auto& [address, value] : before.Cells()) {
            const auto& saved_value = after.CellAt(address);
            if (value == saved_value) continue;
            if (original && original->formulas.count(address)) continue;
            const CellRange cell{address, address};
            if (workbook.HasPivotOutput(before.Id(), cell)) continue;
            if (value.text.empty() && refreshed.HasPivotOutput(before.Id(), cell)) continue;
            const bool same_text = value.text == saved_value.text && value.kind == saved_value.kind;
            const auto original_number = CellNumericValue(value, workbook.date1904);
            const bool normalized_number = original_number &&
                original_number == CellNumericValue(saved_value, workbook.date1904);
            if (!same_text && !normalized_number) {
                throw std::runtime_error("Saving the refreshed workbook would change a cell outside the pivot reports.");
            }
            // Keep the editor's original value and formatting when the writer
            // emits an equivalent numeric value, including ISO date cells.
            after.LoadCell(address, value);
        }
        after.dirty = before.dirty || sheet_index == *sheet;
    }
    return refreshed;
}

SpreadsheetSession XlsxCodec::RefreshFormulonPivot(const SpreadsheetSession& workbook, size_t index) {
    return ChangeFormulonPivot(workbook, index, [](NativePivot& pivot) {
        pivot.book.RefreshPivot(pivot.sheet, pivot.index);
    }, true);
}

SpreadsheetSession XlsxCodec::AddFormulonPivotValues(const SpreadsheetSession& workbook, size_t index,
    const std::vector<PivotValueField>& fields) {
    return ChangeFormulonPivot(workbook, index, [&](NativePivot& pivot) {
        pivot.book.AddPivotValueFields(pivot.sheet, pivot.index, fields);
    });
}
std::vector<PivotValueSetting> XlsxCodec::ReadFormulonPivotValues(const SpreadsheetSession& workbook, size_t index) {
    const auto pivot = OpenFormulonPivot(workbook, index);
    return pivot.book.PivotValueSettings(pivot.sheet, pivot.index);
}

SpreadsheetSession XlsxCodec::UpdateFormulonPivotValues(const SpreadsheetSession& workbook, size_t index,
    const std::vector<PivotSummary>& summaries) {
    return ChangeFormulonPivot(workbook, index, [&](NativePivot& pivot) {
        pivot.book.UpdatePivotValueSummaries(pivot.sheet, pivot.index, summaries);
    });
}

#endif

} // namespace textlt
