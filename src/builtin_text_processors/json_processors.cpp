namespace {

using JsonParams = std::unordered_map<std::string, std::string>;
using JsonPointer = Json::json_pointer;

constexpr std::size_t kMaxJsonDepth = 512;

void RequireSupportedJsonDepth(std::size_t depth) {
  if (depth > kMaxJsonDepth) {
    throw std::runtime_error("Nesting exceeds " + std::to_string(kMaxJsonDepth) + " levels.");
  }
}

Json ParseJson(const std::string& input, const std::string& label, bool syntax_only = false) {
  try {
    if (input.find('\0') != std::string::npos) {
      throw std::runtime_error("Unescaped NUL byte.");
    }
    std::vector<std::unordered_set<std::string>> object_keys;
    return Json::parse(input, [&](int depth, Json::parse_event_t event, Json& value) {
      RequireSupportedJsonDepth(depth);
      // The DOM keeps only one value per key. Reject duplicates before a
      // processor can silently discard an earlier member.
      if (syntax_only) return true;
      if (event == Json::parse_event_t::object_start) {
        object_keys.emplace_back();
      } else if (event == Json::parse_event_t::object_end) {
        object_keys.pop_back();
      } else if (event == Json::parse_event_t::key &&
                 !object_keys.back().insert(value.get_ref<const std::string&>()).second) {
        throw std::runtime_error("Duplicate object key " + value.dump() + ".");
      }
      return true;
    });
  } catch (const std::exception& error) {
    throw std::runtime_error(label + ": " + error.what());
  }
}

int CompareJsonNumbers(const Json& left, const Json& right) {
  if (left.is_number_float() && right.is_number_float()) {
    const auto a = left.get<double>();
    const auto b = right.get<double>();
    return (a > b) - (a < b);
  }
  if (right.is_number_float()) {
    return -CompareJsonNumbers(right, left);
  }
  if (left.is_number_float()) {
    const auto a = left.get<double>();
    if (a < -0x1p63) return -1;
    if (a >= 0x1p64) return 1;
    const Json truncated = a < 0
        ? Json(static_cast<std::int64_t>(a))
        : Json(static_cast<std::uint64_t>(a));
    const int order = CompareJsonNumbers(truncated, right);
    if (order != 0) return order;
    return (a > std::trunc(a)) - (a < std::trunc(a));
  }

  const bool left_negative = !left.is_number_unsigned() && left.get<std::int64_t>() < 0;
  const bool right_negative = !right.is_number_unsigned() && right.get<std::int64_t>() < 0;
  if (left_negative != right_negative) return left_negative ? -1 : 1;
  if (left_negative) {
    const auto a = left.get<std::int64_t>();
    const auto b = right.get<std::int64_t>();
    return (a > b) - (a < b);
  }
  const auto a = left.get<std::uint64_t>();
  const auto b = right.get<std::uint64_t>();
  return (a > b) - (a < b);
}

bool JsonEqual(const Json& left, const Json& right) {
  if (left.is_number() && right.is_number()) return CompareJsonNumbers(left, right) == 0;
  if (left.type() != right.type() || left.size() != right.size()) return false;
  if (left.is_object()) {
    for (const auto& member : left.items()) {
      const auto other = right.find(member.key());
      if (other == right.end() || !JsonEqual(member.value(), *other)) return false;
    }
    return true;
  }
  if (left.is_array()) {
    return std::equal(left.begin(), left.end(), right.begin(), JsonEqual);
  }
  return left == right;
}

Json SortJsonKeys(const Json& value) {
  if (value.is_object()) {
    std::map<std::string, const Json*> members;
    for (const auto& member : value.items()) {
      members.emplace(member.key(), &member.value());
    }
    Json sorted = Json::object();
    for (const auto& [key, child] : members) {
      sorted.emplace(key, SortJsonKeys(*child));
    }
    return sorted;
  }
  if (value.is_array()) {
    Json sorted = Json::array();
    for (const auto& child : value) sorted.push_back(SortJsonKeys(child));
    return sorted;
  }
  return value;
}

template <typename Visitor>
void VisitJson(const Json& value, Visitor&& visit, const JsonPointer& path = JsonPointer(),
               std::size_t depth = 0, const std::string* key = nullptr) {
  RequireSupportedJsonDepth(depth);
  visit(value, path, depth, key);
  if (value.is_object()) {
    for (const auto& member : value.items()) {
      VisitJson(member.value(), visit, path / member.key(), depth + 1, &member.key());
    }
  } else if (value.is_array()) {
    for (std::size_t index = 0; index < value.size(); ++index) {
      VisitJson(value[index], visit, path / index, depth + 1);
    }
  }
}

void CheckJsonDepth(const Json& value, std::size_t depth) {
  RequireSupportedJsonDepth(depth);
  if (value.is_structured()) {
    for (const auto& child : value) CheckJsonDepth(child, depth + 1);
  }
}

void RequireJsonContainer(const Json& parent) {
  if (!parent.is_structured()) {
    throw std::runtime_error("The parent must be an object or array.");
  }
}

void AddJsonElement(Json& value, const JsonPointer& path, const Json& element) {
  if (!path.empty()) RequireJsonContainer(value.at(path.parent_pointer()));
  // Each separator in an encoded pointer contributes one nesting level.
  const auto encoded_path = path.to_string();
  CheckJsonDepth(element, std::count(encoded_path.begin(), encoded_path.end(), '/'));
  value.patch_inplace(Json::array({{{"op", "add"}, {"path", encoded_path}, {"value", element}}}));
}

void RemoveJsonElement(Json& value, const JsonPointer& path) {
  if (path.empty()) {
    value = nullptr;
    return;
  }
  value.at(path);
  value.patch_inplace(Json::array({{{"op", "remove"}, {"path", path.to_string()}}}));
}

void ApplyJsonPatch(Json& value, const Json& patch) {
  if (!patch.is_array()) throw std::runtime_error("JSON Patch must be an array of operations.");
  for (std::size_t index = 0; index < patch.size(); ++index) {
    try {
      const Json& entry = patch[index];
      const auto op = entry.at("op").get<std::string>();
      const JsonPointer path(entry.at("path").get<std::string>());
      if (op == "remove") {
        RemoveJsonElement(value, path);
      } else if (op == "add") {
        AddJsonElement(value, path, entry.at("value"));
      } else if (op == "test") {
        if (!JsonEqual(value.at(path), entry.at("value"))) {
          throw std::runtime_error("Test failed at " + Json(path.to_string()).dump() + ".");
        }
      } else if (op == "copy" || op == "move") {
        const JsonPointer from(entry.at("from").get<std::string>());
        const Json source = value.at(from);
        if (op == "move") {
          if (path == from) continue;
          for (auto parent = path; !parent.empty();) {
            parent = parent.parent_pointer();
            if (parent == from) {
              throw std::runtime_error("Cannot move a value into one of its descendants.");
            }
          }
          RemoveJsonElement(value, from);
        }
        AddJsonElement(value, path, source);
      } else if (op == "replace") {
        const auto encoded_path = path.to_string();
        const Json& replacement = entry.at("value");
        CheckJsonDepth(replacement, std::count(encoded_path.begin(), encoded_path.end(), '/'));
        value.at(path) = replacement;
      } else {
        value.patch_inplace(Json::array({entry}));
      }
    } catch (const std::exception& error) {
      throw std::runtime_error("Patch operation " + std::to_string(index + 1) + ": " + error.what());
    }
  }
}

Json FlattenJson(const Json& value) {
  Json result = Json::object();
  VisitJson(value, [&](const Json& child, const JsonPointer& path, std::size_t, const std::string*) {
    // Container markers preserve empty containers and distinguish array indices
    // from object keys such as "0".
    const std::string key = path.to_string();
    if (child.is_object()) result.emplace(key, Json::object());
    else if (child.is_array()) result.emplace(key, Json::array());
    else result.emplace(key, Json(child));
  });
  return result;
}

struct FlatJsonChild {
  std::string key;
  const std::string* path;
  const Json* marker;
};

using FlatJsonChildren = std::unordered_map<std::string, std::vector<FlatJsonChild>>;

Json RestoreFlatJson(const std::string& path, const Json& marker, const FlatJsonChildren& children,
                    std::size_t depth, std::size_t& visited) {
  RequireSupportedJsonDepth(depth);
  ++visited;
  const auto group = children.find(path);
  if (group == children.end()) return marker;

  RequireJsonContainer(marker);
  if (marker.is_object()) {
    Json result = Json::object();
    for (const auto& child : group->second) {
      result.emplace(child.key, RestoreFlatJson(*child.path, *child.marker, children, depth + 1, visited));
    }
    return result;
  }

  Json result = Json::array();
  auto& array = result.get_ref<Json::array_t&>();
  array.resize(group->second.size());
  for (const auto& child : group->second) {
    std::size_t index = 0;
    const auto* begin = child.key.data();
    const auto* end = begin + child.key.size();
    const auto parsed = std::from_chars(begin, end, index);
    if (parsed.ec != std::errc{} || parsed.ptr != end || index >= array.size() ||
        child.key != std::to_string(index)) {
      throw std::runtime_error("Array indices must start at zero and be consecutive at " + *child.path + ".");
    }
    array[index] = RestoreFlatJson(*child.path, *child.marker, children, depth + 1, visited);
  }
  return result;
}

Json UnflattenJson(const Json& flat) {
  if (!flat.is_object() || !flat.contains("")) {
    throw std::runtime_error("Expected a flattened object with an empty pointer for the root.");
  }
  FlatJsonChildren children;
  for (const auto& entry : flat.items()) {
    const JsonPointer path(entry.key());
    if (entry.value().is_structured() && !entry.value().empty()) {
      throw std::runtime_error("Container markers must be empty objects or arrays.");
    }
    if (!path.empty()) {
      children[path.parent_pointer().to_string()].push_back({path.back(), &entry.key(), &entry.value()});
    }
  }

  std::size_t visited = 0;
  Json restored = RestoreFlatJson("", flat.at(""), children, 0, visited);
  if (visited != flat.size()) {
    throw std::runtime_error("Every flattened path must have a parent container marker.");
  }
  return restored;
}

int JsonSortRank(const Json& value) {
  if (value.is_null()) return 0;
  if (value.is_boolean()) return 1;
  if (value.is_number()) return 2;
  if (value.is_string()) return 3;
  return value.is_array() ? 4 : 5;
}

void SortJsonArray(Json& value) {
  std::stable_sort(value.begin(), value.end(), [](const Json& left, const Json& right) {
    const int left_rank = JsonSortRank(left);
    const int right_rank = JsonSortRank(right);
    if (left_rank != right_rank) return left_rank < right_rank;
    if (left.is_number()) return CompareJsonNumbers(left, right) < 0;
    if (left.is_structured()) return left.dump() < right.dump();
    return left < right;
  });
}

Json RunJsonArrayOperation(const std::string& operation, Json value, const JsonParams& params) {
  if (!value.is_array()) throw std::runtime_error("Expected a JSON array at the root.");
  if (operation == "sort_array") {
    SortJsonArray(value);
  } else if (operation == "reverse_array") {
    std::reverse(value.begin(), value.end());
  } else if (operation == "remove_duplicates") {
    Json unique = Json::array();
    for (auto& item : value) {
      if (std::none_of(unique.begin(), unique.end(), [&](const Json& previous) {
            return JsonEqual(previous, item);
          })) {
        unique.push_back(std::move(item));
      }
    }
    return unique;
  } else if (operation == "filter_array") {
    const Json expected = ParseJson(GetParam(params, "value", ""), "Match value");
    const JsonPointer pointer(GetParam(params, "pointer", ""));
    Json filtered = Json::array();
    for (auto& item : value) {
      if (item.contains(pointer) && JsonEqual(item.at(pointer), expected)) {
        filtered.push_back(std::move(item));
      }
    }
    return filtered;
  } else if (operation == "group_by_key") {
    const auto key = GetParam(params, "key", "");
    Json groups = Json::array();
    for (std::size_t index = 0; index < value.size(); ++index) {
      auto& item = value[index];
      const auto field = item.find(key);
      if (field == item.end()) {
        throw std::runtime_error("Array item " + std::to_string(index) +
                                 " is missing key " + Json(key).dump() + ".");
      }
      auto group = std::find_if(groups.begin(), groups.end(), [&](const Json& candidate) {
        return JsonEqual(candidate.at("value"), *field);
      });
      if (group == groups.end()) {
        groups.push_back({{"value", *field}, {"items", Json::array()}});
        group = std::prev(groups.end());
      }
      group->at("items").push_back(std::move(item));
    }
    return groups;
  }
  return value;
}

Json JsonTraversalReport(const std::string& operation, const Json& value, const JsonParams& params) {
  const auto match_key = GetParam(params, "key", "");
  const Json match_value = operation == "find_value"
      ? ParseJson(GetParam(params, "value", ""), "Match value")
      : Json();
  Json entries = Json::array();
  std::size_t depth = 0;
  std::size_t count = 0;
  Json types = {{"object", 0}, {"array", 0}, {"string", 0},
                {"number", 0}, {"boolean", 0}, {"null", 0}};
  VisitJson(value, [&](const Json& child, const JsonPointer& path, std::size_t level,
                       const std::string* key) {
    ++count;
    depth = std::max(depth, level);
    ++types.at(child.type_name()).get_ref<Json::number_integer_t&>();
    if (operation == "extract_keys" && key) entries.push_back(*key);
    if (operation == "extract_values" && (!child.is_structured() || child.empty())) {
      entries.push_back(child);
    }
    if (operation == "extract_paths" || (operation == "find_key" && key && *key == match_key) ||
        (operation == "find_value" && JsonEqual(child, match_value))) {
      entries.push_back(path.to_string());
    }
  });
  if (operation == "maximum_depth") return depth;
  if (operation == "statistics") {
    return {{"total_values", count}, {"maximum_depth", depth}, {"types", std::move(types)}};
  }
  return entries;
}

void CorrectJsonDiff(Json& patch, const Json& patched, const Json& expected,
                    const JsonPointer& path = JsonPointer()) {
  if (patched.is_object() && expected.is_object()) {
    for (const auto& member : expected.items()) {
      CorrectJsonDiff(patch, patched.at(member.key()), member.value(), path / member.key());
    }
  } else if (patched.is_array() && expected.is_array()) {
    for (std::size_t index = 0; index < expected.size(); ++index) {
      CorrectJsonDiff(patch, patched.at(index), expected[index], path / index);
    }
  } else if (!JsonEqual(patched, expected)) {
    patch.push_back({{"op", "replace"}, {"path", path.to_string()}, {"value", expected}});
  }
}

BuiltinTextProcessorResult ApplyJsonProcessor(const std::string& operation,
                                             const std::string& input,
                                             const JsonParams& params) {
  try {
    if (operation == "escape_string") return {true, Json(input).dump(), {}};
    Json value = ParseJson(input, "Input JSON", operation == "validate");
    if (operation == "validate") return {true, "Valid JSON.", {}};
    if (operation == "unescape_string") {
      if (!value.is_string()) throw std::runtime_error("Expected a quoted JSON string.");
      return {true, value.get<std::string>(), {}};
    }
    if (operation == "minify") return {true, value.dump(), {}};
    if (operation == "sort_keys") value = SortJsonKeys(value);
    else if (operation == "flatten") value = FlattenJson(value);
    else if (operation == "unflatten") value = UnflattenJson(value);
    else if (operation == "diff" || operation == "compare" || operation == "merge" ||
             operation == "patch") {
      const auto other = ParseJson(GetParam(params, "json", ""), "Parameter JSON");
      if (operation == "compare") {
        return {true, JsonEqual(value, other) ? "JSON values are equal." : "JSON values differ.", {}};
      }
      if (operation == "diff") {
        auto patch = Json::diff(value, other);
        // The library compares mixed numeric types with implicit conversions.
        // Verify that its patch also works for exact numeric comparisons.
        const Json patched = value.patch(patch);
        if (!JsonEqual(patched, other)) CorrectJsonDiff(patch, patched, other);
        value = std::move(patch);
      } else if (operation == "merge") {
        value.merge_patch(other);
      } else {
        ApplyJsonPatch(value, other);
      }
    } else if (operation == "pointer" || operation == "insert_element" || operation == "delete_element" ||
               operation == "element_count" || operation == "element_type") {
      const JsonPointer path(GetParam(params, "pointer", ""));
      if (operation == "insert_element") {
        AddJsonElement(value, path, ParseJson(GetParam(params, "value", ""), "Element value"));
      } else if (operation == "delete_element") {
        RemoveJsonElement(value, path);
      } else {
        const Json& element = value.at(path);
        if (operation == "element_count") {
          return {true, std::to_string(element.is_structured() ? element.size() : 0), {}};
        }
        if (operation == "element_type") return {true, element.type_name(), {}};
        return {true, element.dump(2), {}};
      }
    } else if (operation == "sort_array" || operation == "reverse_array" ||
               operation == "remove_duplicates" || operation == "filter_array" || operation == "group_by_key") {
      value = RunJsonArrayOperation(operation, std::move(value), params);
    } else if (operation == "extract_keys" || operation == "extract_values" || operation == "extract_paths" ||
               operation == "find_key" || operation == "find_value" || operation == "statistics" ||
               operation == "maximum_depth") {
      value = JsonTraversalReport(operation, value, params);
    } else if (operation != "format" && operation != "parse") {
      throw std::runtime_error("Unknown JSON processor.");
    }
    return {true, value.dump(2), {}};
  } catch (const std::exception& error) {
    return {false, {}, error.what()};
  }
}

std::vector<TextParserDefinition> CreateJsonProcessors() {
  using Output = TextParserOutput;
  const auto json = [](std::string id, std::string name, std::string description,
                       Output output = Output::ReplaceText, std::vector<TextParserParam> params = {}) {
    return MakeBuiltinDefinition("builtin_json_" + id, std::move(name), std::move(description),
                                 TextParserScope::Code, "JSON", output, std::move(params));
  };
  const auto pointer = TextParam("pointer", "JSON Pointer", "",
      "Use /key/0 to address a child. Leave blank for the root. Escape ~ as ~0 and / as ~1.");
  const auto key = TextParam("key", "Key", "", "Enter the exact object key.");
  const auto value = TextParam("value", "JSON Value", "", "Enter a JSON value, with quotes around strings.");
  const auto other = TextParam("json", "Other JSON", "", "Paste the second JSON value.");
  return {
      json("format", "Format", "Format JSON with two-space indentation."),
      json("minify", "Minify", "Remove insignificant whitespace."),
      json("validate", "Validate", "Check whether the text is valid JSON.", Output::Report),
      json("sort_keys", "Sort Keys", "Sort object keys recursively."),
      json("parse", "Parse JSON", "Parse the input and display the resulting JSON value.", Output::Report),
      json("escape_string", "Escape JSON String", "Encode the text as a quoted JSON string."),
      json("unescape_string", "Unescape JSON String", "Decode a quoted JSON string as plain text."),
      json("flatten", "Flatten", "Map JSON Pointers to values. Empty containers mark object and array types."),
      json("unflatten", "Unflatten", "Rebuild a JSON Pointer map with object and array markers from Flatten."),
      json("diff", "JSON Diff", "Generate a JSON Patch from the input to the other value.", Output::Report, {other}),
      json("patch", "JSON Patch", "Apply an RFC 6902 patch atomically.", Output::ReplaceText,
           {TextParam("json", "JSON Patch", "", "Paste an array of patch operations.")}),
      json("merge", "Merge", "Apply an RFC 7396 merge patch. Null object members remove keys.", Output::ReplaceText,
           {TextParam("json", "Merge Patch", "", "Paste the JSON merge patch.")}),
      json("compare", "Compare", "Compare JSON values structurally. Object key order is ignored.", Output::Report, {other}),
      json("find_key", "Find Key", "List pointers to members with the exact key.", Output::Report, {key}),
      json("find_value", "Find Value", "List pointers to values equal to the supplied JSON.", Output::Report, {value}),
      json("delete_element", "Delete Element", "Remove the member at a pointer. Deleting the root yields null.",
           Output::ReplaceText, {pointer}),
      json("insert_element", "Insert Element", "Add or replace an object member or insert into an array.",
           Output::ReplaceText, {TextParam("pointer", "JSON Pointer", "",
               "Use /key/0 for an index or /key/- to append. Leave blank to replace the root."), value}),
      json("pointer", "Access by JSON Pointer", "Display the value at a JSON Pointer.", Output::Report, {pointer}),
      json("sort_array", "Sort Array", "Sort by type: null, booleans, numbers, strings, arrays, objects. Containers sort by compact JSON."),
      json("reverse_array", "Reverse Array", "Reverse the order of the root array."),
      json("remove_duplicates", "Remove Duplicates", "Keep the first occurrence of each distinct array value."),
      json("filter_array", "Filter Array", "Keep root array elements that match a JSON value.",
           Output::ReplaceText, {TextParam("pointer", "Match Pointer", "", "Use /key to match a member. Leave blank to match whole elements."), value}),
      json("group_by_key", "Group by Key", "Group array objects by key into value and items records.",
           Output::ReplaceText, {key}),
      json("extract_keys", "Extract All Keys", "List object keys in traversal order, including repeated names.", Output::Report),
      json("extract_values", "Extract All Values", "List scalar values and empty containers in traversal order.", Output::Report),
      json("extract_paths", "Extract All Paths", "List all JSON Pointers, starting with the empty root pointer.", Output::Report),
      json("statistics", "JSON Statistics", "Count values by type and report maximum nesting depth.", Output::Report),
      json("element_count", "Element Count", "Count the immediate members or items. Scalars have zero children.",
           Output::Report, {pointer}),
      json("element_type", "Element Type", "Show the JSON type at a pointer. Leave blank for the root.",
           Output::Report, {pointer}),
      json("maximum_depth", "Maximum Nesting Depth", "Show the deepest value's distance from the root (depth zero).", Output::Report),
  };
}

}  // namespace
