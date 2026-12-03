#include "json_tools.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace textlt {
namespace {

struct QueryCondition {
    JsonPointer pointer;
    std::string operation;
    Json expected;
    bool or_with_previous;
};

bool MatchesCondition(const Json& item, const QueryCondition& condition) {
    if (!item.contains(condition.pointer)) return false;
    if (condition.operation == "exists") return true;
    const auto& value = item.at(condition.pointer);
    const auto& expected = condition.expected;
    if (condition.operation == "=") return JsonEqual(value, expected);
    if (condition.operation == "!=") return !JsonEqual(value, expected);
    if (condition.operation == "contains") {
        if (value.is_array()) {
            return std::any_of(value.begin(), value.end(), [&](const Json& entry) {
                return JsonEqual(entry, expected);
            });
        }
        return value.is_string() && expected.is_string() &&
            value.get_ref<const std::string&>().find(expected.get_ref<const std::string&>()) != std::string::npos;
    }
    if (condition.operation == "<") return JsonLess(value, expected);
    if (condition.operation == ">") return JsonLess(expected, value);
    if (condition.operation == "<=") return !JsonLess(expected, value);
    return !JsonLess(value, expected);
}

bool MatchesQuery(const Json& item, const std::vector<QueryCondition>& conditions) {
    bool all = true;
    for (const auto& condition : conditions) {
        if (condition.or_with_previous) {
            if (all) return true;
            all = true;
        }
        all = all && MatchesCondition(item, condition);
    }
    return all;
}

Json ProjectFields(const Json& item, const std::unordered_set<std::string>& fields) {
    if (fields.empty() || fields.count("")) return item;
    const bool nested_fields = std::any_of(fields.begin(), fields.end(), [](const std::string& field) {
        return field.find('/', 1) != std::string::npos;
    });
    Json result = Json::object();
    VisitJson(item, [&](const Json& value, const JsonPointer& path, std::size_t, const std::string* key) {
        const auto name = path.to_string();
        if (fields.count(name)) {
            // Keep nested paths as labels so equal leaf names remain distinct.
            result.emplace(!nested_fields && key ? *key : name, Json(value));
        }
    });
    return result;
}

} // namespace

const TextParserDefinition* FindJsonTool(const std::string& operation) {
    static const auto tools = CreateBuiltinTextProcessors();
    const auto id = "builtin_json_" + operation;
    const auto found = std::find_if(tools.begin(), tools.end(), [&](const auto& tool) {
        return tool.id == id;
    });
    return found == tools.end() ? nullptr : &*found;
}

std::vector<JsonPathEntry> ListJsonPaths(const Json& value) {
    std::vector<JsonPathEntry> paths;
    std::size_t line = 0;
    std::size_t open_containers = 0;
    VisitJson(value, [&](const Json& child, const JsonPointer& path, std::size_t depth, const std::string*) {
        line += open_containers - depth;
        paths.push_back({path.to_string(), line++});
        open_containers = depth + (child.is_structured() && !child.empty() ? 1 : 0);
    });
    return paths;
}

Json RunJsonQuery(const Json& input, const JsonQuery& query) {
    const auto& collection = input.at(JsonPointer(query.collection));
    if (!collection.is_array()) throw std::runtime_error("The collection pointer must address a JSON array.");

    std::vector<QueryCondition> conditions;
    for (const auto& item : query.conditions) {
        const auto& op = item.operation;
        if (op != "=" && op != "!=" && op != "<" && op != ">" &&
            op != "<=" && op != ">=" && op != "exists" && op != "contains") {
            throw std::runtime_error("Use =, !=, <, >, <=, >=, exists, or contains for the condition operator.");
        }
        conditions.push_back({JsonPointer(item.pointer), op,
            op == "exists" ? Json() : ParseJson(item.value, "Condition value"),
            !conditions.empty() && item.or_with_previous});
    }
    std::unordered_set<std::string> fields;
    for (const auto& field : query.fields) fields.insert(JsonPointer(field).to_string());

    std::vector<const Json*> rows;
    for (const auto& item : collection) {
        if (MatchesQuery(item, conditions)) rows.push_back(&item);
    }
    if (query.sort) {
        const JsonPointer field(*query.sort);
        std::stable_sort(rows.begin(), rows.end(), [&](const Json* left, const Json* right) {
            const bool a = left->contains(field);
            const bool b = right->contains(field);
            if (!a || !b) return a && !b;
            return query.descending ? JsonLess(right->at(field), left->at(field))
                                    : JsonLess(left->at(field), right->at(field));
        });
    }
    if (query.limit && rows.size() > *query.limit) rows.resize(*query.limit);

    Json result = Json::array();
    if (query.group) {
        for (const auto* row : rows) result.push_back(*row);
        result = GroupJsonArray(std::move(result), JsonPointer(*query.group));
        for (auto& group : result) {
            for (auto& row : group.at("items")) row = ProjectFields(row, fields);
        }
    } else {
        for (const auto* row : rows) result.push_back(ProjectFields(*row, fields));
    }
    return result;
}

void JsonToolsSession::SetSource(std::string text) {
    original_ = std::move(text);
    Stage(original_);
}

void JsonToolsSession::Stage(std::string result) {
    working_ = std::move(result);
    report_.reset();
    matches_.clear();
}

bool JsonToolsSession::Run(const std::string& operation,
                          const std::unordered_map<std::string, std::string>& params,
                          std::string& error) {
    const auto* tool = FindJsonTool(operation);
    if (!tool) {
        error = "JSON processor unavailable.";
        return false;
    }
    auto result = ApplyBuiltinTextProcessor(*tool, working_, params);
    if (!result.success) {
        error = std::move(result.error);
        return false;
    }
    if (tool->output == TextParserOutput::Report) report_ = std::move(result.text);
    else Stage(std::move(result.text));
    error.clear();
    return true;
}

bool JsonToolsSession::Query(const JsonQuery& query, std::string& error) {
    try {
        Stage(RunJsonQuery(ParseJson(working_, "Input JSON"), query).dump(2));
        error.clear();
        return true;
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool JsonToolsSession::Search(bool by_key, const std::string& term, std::string& error) {
    const std::string operation = by_key ? "find_key" : "find_value";
    if (!Run(operation, {{by_key ? "key" : "value", term}}, error)) return false;
    matches_ = Json::parse(*report_).get<std::vector<std::string>>();
    return true;
}

bool JsonToolsSession::SetElement(const std::string& pointer, const std::string& value,
                                  bool insert, std::string& error) {
    if (insert) return Run("insert_element", {{"pointer", pointer}, {"value", value}}, error);
    try {
        const auto patch = Json::array({{{"op", "replace"}, {"path", pointer},
                                        {"value", ParseJson(value, "Element value")}}});
        return Run("patch", {{"json", patch.dump()}}, error);
    } catch (const std::exception& failure) {
        error = failure.what();
        return false;
    }
}

bool JsonToolsSession::ShowUniqueKeys(std::string& error) {
    if (!Run("extract_keys", {}, error)) return false;
    std::unordered_set<std::string> seen;
    Json unique = Json::array();
    const auto keys = Json::parse(*report_);
    for (const auto& key : keys) {
        if (seen.insert(key.get_ref<const std::string&>()).second) unique.push_back(key);
    }
    report_ = Json{{"count", unique.size()}, {"keys", std::move(unique)}}.dump(2);
    return true;
}

} // namespace textlt
