#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <unordered_set>
#include <vector>

#include "json_utils.hpp"

namespace textlt {

using JsonPointer = Json::json_pointer;

constexpr std::size_t kMaxJsonDepth = 512;

inline void RequireSupportedJsonDepth(std::size_t depth) {
  if (depth > kMaxJsonDepth) {
    throw std::runtime_error("Nesting exceeds " + std::to_string(kMaxJsonDepth) + " levels.");
  }
}

inline Json ParseJson(const std::string& input, const std::string& label, bool syntax_only = false) {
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

inline int CompareJsonNumbers(const Json& left, const Json& right) {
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

inline bool JsonEqual(const Json& left, const Json& right) {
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

inline int JsonSortRank(const Json& value) {
  if (value.is_null()) return 0;
  if (value.is_boolean()) return 1;
  if (value.is_number()) return 2;
  if (value.is_string()) return 3;
  return value.is_array() ? 4 : 5;
}

inline bool JsonLess(const Json& left, const Json& right) {
  const int left_rank = JsonSortRank(left);
  const int right_rank = JsonSortRank(right);
  if (left_rank != right_rank) return left_rank < right_rank;
  if (left.is_number()) return CompareJsonNumbers(left, right) < 0;
  if (left.is_structured()) return left.dump() < right.dump();
  return left < right;
}

inline Json GroupJsonArray(Json value, const JsonPointer& field) {
  Json groups = Json::array();
  for (std::size_t index = 0; index < value.size(); ++index) {
    auto& item = value[index];
    if (!item.contains(field)) {
      throw std::runtime_error("Array item " + std::to_string(index) +
                               " is missing " + Json(field.to_string()).dump() + ".");
    }
    const auto& key = item.at(field);
    auto group = std::find_if(groups.begin(), groups.end(), [&](const Json& candidate) {
      return JsonEqual(candidate.at("value"), key);
    });
    if (group == groups.end()) {
      groups.push_back({{"value", key}, {"items", Json::array()}});
      group = std::prev(groups.end());
    }
    group->at("items").push_back(std::move(item));
  }
  return groups;
}

} // namespace textlt
