#include "json_tools.hpp"

#include <iostream>
#include <stdexcept>

namespace {

void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

} // namespace

int main() try {
    using namespace textlt;
    JsonToolsSession session;
    const std::string source = R"({"z":[{"id":2,"active":true},{"id":1,"active":false}],"a":true})";
    session.SetSource(source);
    std::string error;
    Check(session.Run("format", {}, error) && session.Working() != source, "Formatting must stage a result");
    const auto formatted = session.Working();
    Check(session.Run("validate", {}, error) && session.Result() == "Valid JSON.", "Validation report");
    Check(session.Working() == formatted && session.Original() == source, "A report must leave both inputs intact");
    Check(!session.Run("patch", {{"json", R"([{"op":"remove","path":"/invalid"}])"}}, error),
        "An invalid patch must fail");
    Check(!error.empty() && session.Working() == formatted, "An invalid patch must preserve the staged result");
    Check(session.Search(true, "active", error) &&
        session.Matches() == std::vector<std::string>{"/z/0/active", "/z/1/active"}, "Search paths");
    Check(session.SetElement("/z/1/id", "5", false, error), "Edit element");
    Check(session.SetElement("/z/-", R"({"id":8})", true, error), "Append element");
    Check(session.Run("delete_element", {{"pointer", "/a"}}, error), "Delete element");
    Check(session.ShowUniqueKeys(error) && Json::parse(session.Result()).at("count") == 3, "Unique keys");
    Check(session.Run("minify", {}, error) && session.Working() ==
        R"({"z":[{"id":2,"active":true},{"id":5,"active":false},{"id":8}]})", "Sequential staging");
    Check(session.Original() == source, "Operations must preserve source text");

    const auto input = Json::parse(R"({"rows":[
        {"z":0,"id":2,"active":true,"kind":"a"},
        {"z":1,"id":1,"active":true,"kind":"a"},
        {"z":2,"id":3,"active":false,"kind":"b"},
        {"z":3,"id":4,"active":true,"kind":"c"}
    ]})");
    JsonQuery query;
    query.collection = "/rows";
    query.conditions = {{"/active", "=", "true"}, {"/id", "<=", "2"}, {"/kind", "=", "\"b\"", true}};
    query.sort = "/id";
    query.descending = true;
    query.group = "/kind";
    query.limit = 2;
    query.fields = {"/id", "/z"};
    Check(RunJsonQuery(input, query).dump() ==
        R"([{"value":"b","items":[{"z":2,"id":3}]},{"value":"a","items":[{"z":0,"id":2}]}])",
        "Query filtering, AND/OR precedence, order, grouping, projection and limit");
    query.limit = 0;
    Check(RunJsonQuery(input, query).empty(), "Zero limit yields no results");

    const auto paths = ListJsonPaths(Json::parse(R"({"a":[{},{"b":2}],"c":3})"));
    Check(paths.size() == 6 && paths[4].path == "/a/1/b" && paths[4].line == 4 &&
        paths[5].line == 7, "Navigation lines must include closing container rows");
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
