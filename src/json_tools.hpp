#pragma once

#include "builtin_text_processors.hpp"
#include "json_processing.hpp"

#include <optional>

namespace textlt {

struct JsonCondition {
    std::string pointer;
    std::string operation;
    std::string value;
    bool or_with_previous = false;
};

struct JsonQuery {
    std::string collection;
    std::vector<JsonCondition> conditions;
    std::vector<std::string> fields;
    std::optional<std::string> sort;
    bool descending = false;
    std::optional<std::string> group;
    std::optional<std::size_t> limit;
};

struct JsonPathEntry {
    std::string path;
    std::size_t line;
};

const TextParserDefinition* FindJsonTool(const std::string& operation);
std::vector<JsonPathEntry> ListJsonPaths(const Json& value);
Json RunJsonQuery(const Json& input, const JsonQuery& query);

class JsonToolsSession {
public:
    void SetSource(std::string text);
    bool Run(const std::string& operation,
             const std::unordered_map<std::string, std::string>& params,
             std::string& error);
    bool Query(const JsonQuery& query, std::string& error);
    bool Search(bool by_key, const std::string& term, std::string& error);
    bool SetElement(const std::string& pointer, const std::string& value, bool insert, std::string& error);
    bool ShowUniqueKeys(std::string& error);
    const std::string& Original() const { return original_; }
    const std::string& Working() const { return working_; }
    const std::string& Result() const { return report_ ? *report_ : working_; }
    const std::vector<std::string>& Matches() const { return matches_; }
    bool HasReport() const { return report_.has_value(); }

private:
    void Stage(std::string result);
    std::string original_;
    std::string working_;
    std::optional<std::string> report_;
    std::vector<std::string> matches_;
};

} // namespace textlt
