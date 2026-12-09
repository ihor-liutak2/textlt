#include "sheet/formulon_xlsx.hpp"

#include <miniz.h>
#include <pugixml.hpp>

#include <charconv>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace textlt {
namespace {

constexpr std::string_view kSheet = "http://schemas.openxmlformats.org/spreadsheetml/2006/main";
constexpr std::string_view kTypes = "http://schemas.openxmlformats.org/package/2006/content-types";
constexpr std::string_view kPackageRels = "http://schemas.openxmlformats.org/package/2006/relationships";
constexpr std::string_view kOfficeRels = "http://schemas.openxmlformats.org/officeDocument/2006/relationships";
constexpr uint64_t kMaxExpandedBytes = 256ULL * 1024 * 1024;

std::string_view Namespace(pugi::xml_node node, std::string_view prefix) {
    const auto declaration = prefix.empty() ? std::string("xmlns") : "xmlns:" + std::string(prefix);
    for (; node.type() == pugi::node_element; node = node.parent()) {
        if (const auto attribute = node.attribute(declaration.c_str())) return attribute.value();
    }
    return {};
}

std::string_view ElementNamespace(pugi::xml_node node) {
    const std::string_view name = node.name();
    const auto colon = name.find(':');
    return Namespace(node, colon == name.npos ? std::string_view{} : name.substr(0, colon));
}

struct XmlBuffer : pugi::xml_writer {
    std::string bytes;
    void write(const void* data, size_t size) override {
        bytes.append(static_cast<const char*>(data), size);
    }
};

bool FillImplicitCellAddresses(pugi::xml_node worksheet) {
    constexpr uint32_t max_rows = 1'048'576;
    constexpr uint32_t max_columns = 16'384;
    uint32_t row_index = 0;
    bool changed = false;
    for (auto row : worksheet.child("sheetData").children("row")) {
        ++row_index;
        if (const auto address = row.attribute("r")) row_index = address.as_uint();
        if (!row_index || row_index > max_rows) return changed;
        uint32_t column = 0;
        for (auto cell : row.children("c")) {
            if (const auto ref = cell.attribute("r")) {
                std::string_view address = ref.value();
                column = 0;
                if (!address.empty() && address.front() == '$') address.remove_prefix(1);
                while (!address.empty() && address.front() >= 'A' && address.front() <= 'Z') {
                    column = column * 26 + static_cast<uint32_t>(address.front() - 'A' + 1);
                    address.remove_prefix(1);
                    if (column > max_columns) return changed;
                }
                if (!address.empty() && address.front() == '$') address.remove_prefix(1);
                uint32_t explicit_row = 0;
                const auto parsed = std::from_chars(address.data(), address.data() + address.size(), explicit_row);
                if (!column || parsed.ec != std::errc{} || parsed.ptr != address.data() + address.size() ||
                    !explicit_row || explicit_row > max_rows) return changed;
            } else {
                if (++column > max_columns) return changed;
                std::string name;
                for (auto remaining = column; remaining; remaining = (remaining - 1) / 26) {
                    name.insert(name.begin(), static_cast<char>('A' + (remaining - 1) % 26));
                }
                name += std::to_string(row_index);
                cell.append_attribute("r") = name.c_str();
                changed = true;
            }
        }
    }
    return changed;
}

std::string NormalizeXml(const void* bytes, size_t size) {
    pugi::xml_document document;
    if (!document.load_buffer(bytes, size, pugi::parse_full | pugi::parse_ws_pcdata)) return {};
    const auto root = document.document_element();
    const std::string root_namespace(ElementNamespace(root));
    if (root_namespace != kSheet && root_namespace != kTypes && root_namespace != kPackageRels) return {};

    bool changed = false;
    // Process children before parents so namespace resolution always sees the
    // original default namespace for unprefixed descendants.
    auto node = root;
    while (node.first_child()) node = node.first_child();
    while (node) {
        if (node.type() == pugi::node_element) {
            const std::string_view name = node.name();
            const auto colon = name.find(':');
            if (colon != name.npos && ElementNamespace(node) == root_namespace) {
                // A conflicting default declaration would change the meaning
                // of unprefixed content. Leave this element as written.
                const auto default_namespace = Namespace(node, {});
                if (default_namespace.empty() || default_namespace == root_namespace) {
                    if (default_namespace.empty()) {
                        if (auto declaration = node.attribute("xmlns")) declaration.set_value(root_namespace.c_str());
                        else node.append_attribute("xmlns") = root_namespace.c_str();
                        for (auto child : node.children()) {
                            if (child.type() == pugi::node_element &&
                                std::string_view(child.name()).find(':') == std::string_view::npos &&
                                !child.attribute("xmlns")) {
                                child.append_attribute("xmlns") = "";
                            }
                        }
                    }
                    node.set_name(std::string(name.substr(colon + 1)).c_str());
                    changed = true;
                }
            }
            if (root_namespace == kSheet) {
                for (auto attribute : node.attributes()) {
                    const std::string_view key = attribute.name();
                    const auto separator = key.find(':');
                    if (separator == key.npos || key.substr(0, separator) == "r" ||
                        Namespace(node, key.substr(0, separator)) != kOfficeRels) continue;
                    const auto canonical_uri = Namespace(node, "r");
                    if (!canonical_uri.empty() && canonical_uri != kOfficeRels) continue;
                    const auto canonical_name = "r:" + std::string(key.substr(separator + 1));
                    if (node.attribute(canonical_name.c_str())) continue;
                    if (canonical_uri.empty()) node.append_attribute("xmlns:r") = kOfficeRels.data();
                    attribute.set_name(canonical_name.c_str());
                    changed = true;
                }
            }
        }
        if (node == root) break;
        if (auto next = node.next_sibling()) {
            node = next;
            while (node.first_child()) node = node.first_child();
        } else {
            node = node.parent();
        }
    }
    if (root_namespace == kSheet && std::string_view(root.name()) == "worksheet") {
        changed = FillImplicitCellAddresses(root) || changed;
    }
    if (!changed) return {};
    XmlBuffer output;
    document.save(output, "", pugi::format_raw, pugi::encoding_utf8);
    return std::move(output.bytes);
}

struct Reader {
    mz_zip_archive archive{};
    ~Reader() { mz_zip_reader_end(&archive); }
};

struct Writer {
    mz_zip_archive archive{};
    ~Writer() { mz_zip_writer_end(&archive); }
};

} // namespace

std::vector<uint8_t> NormalizeFormulonXlsx(const std::vector<uint8_t>& input) {
    Reader input_zip;
    if (!mz_zip_reader_init_mem(&input_zip.archive, input.data(), input.size(), 0)) return {};
    const auto count = mz_zip_reader_get_num_files(&input_zip.archive);
    if (count > 2048) return {};
    Writer output_zip;
    if (!mz_zip_writer_init_heap(&output_zip.archive, 0, 0)) return {};

    bool changed = false;
    uint64_t expanded = 0;
    for (mz_uint index = 0; index < count; ++index) {
        mz_zip_archive_file_stat info{};
        if (!mz_zip_reader_file_stat(&input_zip.archive, index, &info) || info.m_is_encrypted ||
            mz_zip_reader_get_filename(&input_zip.archive, index, nullptr, 0) > sizeof(info.m_filename)) {
            return {};
        }
        const std::string_view name = info.m_filename;
        const auto dot = name.find_last_of('.');
        const auto extension = dot == name.npos ? std::string_view{} : name.substr(dot + 1);
        std::string xml;
        if (!info.m_is_directory && (extension == "xml" || extension == "rels")) {
            if (info.m_uncomp_size > kMaxExpandedBytes - expanded ||
                (info.m_uncomp_size && !info.m_comp_size) ||
                (info.m_comp_size && info.m_uncomp_size / info.m_comp_size > 1024)) return {};
            expanded += info.m_uncomp_size;
            size_t size = 0;
            const std::unique_ptr<void, decltype(&mz_free)> data(
                mz_zip_reader_extract_to_heap(&input_zip.archive, index, &size, 0), mz_free);
            if (!data) return {};
            xml = NormalizeXml(data.get(), size);
        }
        if (xml.empty()) {
            if (!mz_zip_writer_add_from_zip_reader(&output_zip.archive, &input_zip.archive, index)) return {};
        } else {
            if (!mz_zip_writer_add_mem(&output_zip.archive, info.m_filename, xml.data(), xml.size(),
                    MZ_DEFAULT_COMPRESSION)) return {};
            changed = true;
        }
    }

    if (!changed) return {};
    void* data = nullptr;
    size_t size = 0;
    if (!mz_zip_writer_finalize_heap_archive(&output_zip.archive, &data, &size)) return {};
    const std::unique_ptr<void, decltype(&mz_free)> buffer(data, mz_free);
    const auto bytes = static_cast<const uint8_t*>(buffer.get());
    return {bytes, bytes + size};
}

} // namespace textlt
