#include <iostream>
#include "builtin_text_processors.hpp"

#include <cassert>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

const textlt::TextParserDefinition& FindProcessor(const std::string& id) {
  static const std::vector<textlt::TextParserDefinition> processors = textlt::CreateBuiltinTextProcessors();
  for (const auto& processor : processors) {
    if (processor.id == id || processor.builtin_id == id) {
      return processor;
    }
  }
  assert(false && "Missing built-in processor");
  return processors.front();
}

std::string Apply(
    const std::string& id,
    const std::string& input,
    const std::unordered_map<std::string, std::string>& params = {}) {
  const textlt::BuiltinTextProcessorResult result =
      textlt::ApplyBuiltinTextProcessor(FindProcessor(id), input, params);
  assert(result.success && result.error.c_str());
  return result.text;
}

void TestPunctuationPack() {
  std::cerr << "TestPunctuationPack\n";
  assert(Apply("builtin_punctuation_normalize_ellipsis", "Так...") == "Так…");
  assert(Apply("builtin_punctuation_normalize_dashes", "а -- б") == "а — б");
  assert(Apply("builtin_punctuation_fix_spaces", "Привіт ,світе !") == "Привіт, світе!");
  assert(Apply("builtin_punctuation_normalize_ukrainian_apostrophe", "п'ять м`яч") == "п’ять м’яч");
  assert(Apply("builtin_punctuation_normalize_dialogue_dashes", "- Привіт\n– Так") == "— Привіт\n— Так");
}

void TestTablesPack() {
  std::cerr << "TestTablesPack\n";
  assert(Apply("builtin_table_normalize_semicolon_rows", " A ;  B  ; C \nD;E; F") == "A; B; C\nD; E; F");
  assert(Apply("builtin_table_tabs_to_semicolon_rows", "A\tB\tC") == "A; B; C");
  assert(Apply("builtin_table_multispace_to_semicolon_rows", "A  B   C", {{"min_spaces", "2"}}) == "A; B; C");
  assert(Apply("builtin_table_extract_column", "A; B; C\nD; E; F", {{"column", "2"}}) == "B\nE");
  assert(Apply("builtin_table_remove_column", "A; B; C\nD; E; F", {{"column", "2"}}) == "A; C\nD; F");
  assert(Apply("builtin_table_remove_duplicate_rows", "A; B\n A ; B \nC; D") == "A; B\nC; D");
}

void TestMarkdownPack() {
  std::cerr << "TestMarkdownPack\n";
  assert(Apply("builtin_markdown_add_heading", "Title", {{"level", "2"}}) == "## Title");
  assert(Apply("builtin_markdown_remove_headings", "## Title") == "Title");
  assert(Apply("builtin_markdown_bullet_list", "one\ntwo") == "- one\n- two");
  assert(Apply("builtin_markdown_numbered_list", "one\ntwo") == "1. one\n2. two");
  assert(Apply("builtin_markdown_renumber_list", "4. one\n9. two") == "1. one\n2. two");
  assert(Apply("builtin_markdown_quote_block", "one\ntwo") == "> one\n> two");
  assert(Apply("builtin_markdown_bold", "word") == "**word**");
  assert(Apply("builtin_markdown_italic", "word") == "*word*");
  assert(Apply("builtin_markdown_strip_formatting", "## **Title**\n- [Link](https://example.com)") == "Title\nLink");
  const std::string headings = Apply("builtin_markdown_extract_headings", "# A\nText\n## B");
  assert(headings.find("Line 1: H1 A") != std::string::npos);
  assert(headings.find("Line 3: H2 B") != std::string::npos);
  assert(Apply("builtin_markdown_generate_toc", "# A\nText\n## B") == "- A\n  - B\n");
}

void TestAnalysisPack2() {
  std::cerr << "TestAnalysisPack2\n";
  const std::string mixed = Apply("builtin_analysis_mixed_cyrillic_latin", "Тext Cloud Сloud");
  assert(mixed.find("Тext") != std::string::npos);
  assert(mixed.find("Сloud") != std::string::npos);

  const std::string frequency = Apply("builtin_analysis_word_frequency", "one two two три три три", {{"top_count", "2"}, {"min_length", "2"}});
  assert(frequency.find("три: 3") != std::string::npos);
  assert(frequency.find("two: 2") != std::string::npos);

  const std::string long_sentence = Apply("builtin_analysis_long_sentences", "Short. This sentence is very long indeed.", {{"max_sentence_length", "10"}});
  assert(long_sentence.find("Total: 1") != std::string::npos);

  const std::string repeated = Apply("builtin_analysis_repeated_words", "This is is repeated.");
  assert(repeated.find("is") != std::string::npos);

  const std::string quotes = Apply("builtin_analysis_unbalanced_quotes", "«one» «two");
  assert(quotes.find("unbalanced") != std::string::npos);

  const std::string brackets = Apply("builtin_analysis_unbalanced_brackets", "one (two]");
  assert(brackets.find("Total issues:") != std::string::npos);

  const std::string suspicious = Apply("builtin_analysis_suspicious_punctuation", "Hi ,there!!");
  assert(suspicious.find("space before punctuation") != std::string::npos);
  assert(suspicious.find("repeated punctuation") != std::string::npos);
}

void CheckJson(bool condition, const std::string& context) {
  if (!condition) throw std::runtime_error(context);
}

void TestJsonProcessors() {
  using textlt::TextParserOutput;
  using Params = std::unordered_map<std::string, std::string>;
  const auto json = [](const std::string& action, const std::string& input, const Params& params = {}) {
    const auto& definition = FindProcessor("builtin_json_" + action);
    CheckJson(definition.group == "JSON" && definition.scope == textlt::TextParserScope::Code, action);
    const auto result = textlt::ApplyBuiltinTextProcessor(definition, input, params);
    CheckJson(result.success, action + ": " + result.error);
    return result.text;
  };
  const auto equal = [&](const std::string& actual, const std::string& expected) {
    CheckJson(json("minify", actual) == expected, "Unexpected JSON: " + actual);
  };
  const auto fails = [](const std::string& action, const std::string& input, const Params& params = {}) {
    const auto result = textlt::ApplyBuiltinTextProcessor(FindProcessor("builtin_json_" + action), input, params);
    CheckJson(!result.success && result.text.empty() && !result.error.empty(), action + " should fail");
  };
  const std::string input = R"({"z":[{"b":2,"a":1},{}],"a":true})";
  CheckJson(json("format", input).find("\n  \"z\"") != std::string::npos, "Format preserves key order");
  CheckJson(json("minify", json("format", input)) == input, "Minify preserves key order");
  equal(json("sort_keys", input), R"({"a":true,"z":[{"a":1,"b":2},{}]})");
  CheckJson(FindProcessor("builtin_json_validate").output == TextParserOutput::Report, "Validate reports");
  CheckJson(json("validate", "null") == "Valid JSON.", "Validate accepts scalar roots");
  equal(json("parse", input), input);
  fails("validate", R"({"x":})");
  CheckJson(json("validate", R"({"a":1,"a":2})") == "Valid JSON.", "Validate checks JSON syntax");
  fails("format", R"({"z":[{"a":1,"a":2}]})");
  equal(json("format", R"({"a":{"a":1}})"), R"({"a":{"a":1}})");
  fails("validate", std::string("null\0true", 9));
  fails("validate", std::string(514, '[') + std::string(514, ']'));
  const std::string plain = "Unicode ☀, quotes \", slash \\, and a newline\n";
  CheckJson(json("unescape_string", json("escape_string", plain)) == plain, "String round trip");
  fails("unescape_string", R"("bad\q")");
  fails("unescape_string", "123");

  const std::string nested = R"({"z":{"0":{"":[]},"a/b":{"~":{}}},"one":[null,{"k":true}]})";
  const auto flat = json("flatten", nested);
  equal(json("unflatten", flat), nested);
  CheckJson(flat.find("/z/a~1b/~0") != std::string::npos, "Escaped flattened path");
  for (const auto* root : {"[]", "{}", "null", "42", "\"abc\"", "[{},[]]"}) {
    equal(json("unflatten", json("flatten", root)), root);
  }
  equal(json("unflatten", R"({"/array/1":2,"/array":[],"/array/0":1,"":{},"/z":true})"),
        R"({"array":[1,2],"z":true})");
  fails("unflatten", R"({"":[],"/999999999":1})");
  fails("unflatten", R"({"":{},"/missing/child":1})");
  fails("unflatten", R"({"":{},"/a":3,"/a/b":4})");
  fails("unflatten", R"({"":{},"a":3})");

  const auto patch = json("diff", input, {{"json", R"({"a":true,"z":[{"b":7,"a":1},{}],"new":4})"}});
  equal(json("patch", input, {{"json", patch}}), R"({"z":[{"b":7,"a":1},{}],"a":true,"new":4})");
  equal(json("diff", R"({"b":1,"a":3})", {{"json", R"({"a":3,"b":1})"}}), "[]");
  const auto numeric_patch = json("diff", R"({"z":18446744073709551615,"a":true})",
      {{"json", R"({"a":true,"z":-1})"}});
  equal(json("patch", R"({"z":18446744073709551615,"a":true})", {{"json", numeric_patch}}),
        R"({"z":-1,"a":true})");
  equal(json("patch", R"({"z":[1,2,3],"a":{"b":1,"a":2}})", {{"json", R"([
    {"op":"test","path":"/a","value":{"a":2,"b":1}},
    {"op":"move","from":"/z/0","path":"/z/2"},
    {"op":"copy","from":"/a","path":"/copied"},
    {"op":"remove","path":"/a/b"}
  ])"}}), R"({"z":[2,3,1],"a":{"a":2},"copied":{"b":1,"a":2}})");
  fails("patch", R"({"a":1})", {{"json", R"([
    {"op":"add","path":"/b","value":2},{"op":"add","path":"/a/x","value":3}
  ])"}});
  fails("patch", R"({"a":1})", {{"json", R"([{"op":"remove","path":"/a/x"}])"}});
  fails("patch", R"({"a":{}})", {{"json", R"([{"op":"move","from":"/a","path":"/a/b"}])"}});
  equal(json("merge", R"({"z":1,"a":{"b":2,"a":3},"old":1})",
      {{"json", R"({"new":2,"old":null,"a":{"b":5,"new":6}})"}}), R"({"z":1,"a":{"b":5,"a":3,"new":6},"new":2})");
  CheckJson(json("compare", R"({"z":[1.0],"a":true})", {{"json", R"({"a":true,"z":[1]})"}}) ==
      "JSON values are equal.", "Compare ignores object order");
  CheckJson(json("compare", "9007199254740993", {{"json", "9007199254740992.0"}}) ==
      "JSON values differ.", "Compare distinguishes adjacent large numbers");

  equal(json("find_key", input, {{"key", "a"}}), R"(["/z/0/a","/a"])");
  equal(json("find_value", R"({"z":[true,1],"a":true})", {{"value", "true"}}), R"(["/z/0","/a"])");
  equal(json("find_value", "null", {{"value", "null"}}), R"([""])");
  equal(json("delete_element", input, {{"pointer", "/z/0"}}), R"({"z":[{}],"a":true})");
  equal(json("insert_element", input, {{"pointer", "/z/0"}, {"value", "42"}}), R"({"z":[42,{"b":2,"a":1},{}],"a":true})");
  equal(json("insert_element", "[1]", {{"pointer", "/-"}, {"value", "2"}}), "[1,2]");
  equal(json("pointer", nested, {{"pointer", "/z/a~1b/~0"}}), "{}");
  equal(json("pointer", nested), nested);
  fails("pointer", "[1]", {{"pointer", "/01"}});
  fails("pointer", input, {{"pointer", "/z/~2"}});
  fails("insert_element", R"({"a":null})", {{"pointer", "/a/b"}, {"value", "1"}});
  fails("delete_element", "[]", {{"pointer", "/0"}});

  equal(json("sort_array", R"([10,2,true,false,null,"b","a",{},[],18446744073709551615,-1])"),
      R"([null,false,true,-1,2,10,18446744073709551615,"a","b",[],{}])");
  equal(json("reverse_array", "[1,2,3]"), "[3,2,1]");
  equal(json("remove_duplicates", R"([2,1,2,{"z":1,"a":2},{"a":2,"z":1},2.0])"),
      R"([2,1,{"z":1,"a":2}])");
  equal(json("filter_array", R"([{"a":1},{"a":2},1,{"z":0,"a":1}])", {{"pointer", "/a"}, {"value", "1"}}),
      R"([{"a":1},{"z":0,"a":1}])");
  equal(json("filter_array", R"([1,"1",2])", {{"value", "\"1\""}}), R"(["1"])");
  equal(json("filter_array", R"([{"":1},{"":2},1])", {{"pointer", "/"}, {"value", "1"}}), R"([{"":1}])");
  equal(json("group_by_key", R"([{"k":"1"},{"k":1},{"k":1.0,"z":1}])", {{"key", "k"}}),
      R"([{"value":"1","items":[{"k":"1"}]},{"value":1,"items":[{"k":1},{"k":1.0,"z":1}]}])");
  fails("group_by_key", "[{}]", {{"key", "k"}});
  fails("reverse_array", "{}");

  equal(json("extract_keys", input), R"(["z","b","a","a"])");
  equal(json("extract_values", input), "[2,1,{},true]");
  equal(json("extract_paths", input), R"(["","/z","/z/0","/z/0/b","/z/0/a","/z/1","/a"])");
  equal(json("statistics", input),
      R"({"total_values":7,"maximum_depth":3,"types":{"object":3,"array":1,"string":0,"number":2,"boolean":1,"null":0}})");
  CheckJson(json("element_count", input, {{"pointer", "/z"}}) == "2", "Array count");
  CheckJson(json("element_count", "null") == "0", "Scalar count");
  CheckJson(json("element_type", input, {{"pointer", "/z/0/a"}}) == "number", "Nested type");
  CheckJson(json("maximum_depth", input) == "3" && json("maximum_depth", "{}") == "0", "Depth");
}

}  // namespace

int main() {
  TestPunctuationPack();
  TestTablesPack();
  TestMarkdownPack();
  TestAnalysisPack2();
  TestJsonProcessors();
  return 0;
}
