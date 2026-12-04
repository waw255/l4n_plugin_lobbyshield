#pragma once
#include "core/core.h"
#include <memory>

namespace lobbyscreening {
enum class FilterType { Ip, Metadata, JoinData };
struct TypedFilterRule {
  FilterType type = FilterType::Ip;
  bool enabled = true;
  std::string text;
  bool operator==(const TypedFilterRule &other) const {
    return type == other.type && enabled == other.enabled && text == other.text;
  }
};
// Missing data is a third value, never an implicit zero or empty string.
enum class FilterTruth { Unknown, False, True };
using FilterFields = std::vector<std::pair<std::string, std::string>>;
struct FilterExpressionNode;
class FilterExpression {
public:
  bool compile(const std::string &text);
  FilterTruth evaluate(const FilterFields &fields,
                       bool source_available = true) const;
  const std::string &error() const { return error_; }

private:
  std::shared_ptr<const FilterExpressionNode> root_;
  std::string error_;
};
struct CompiledTypedRule {
  TypedFilterRule rule;
  FilterExpression expression;
  std::uint32_t ip = 0;
  std::uint16_t port = 0;
  std::string error;
};
class TypedFilterSet {
public:
  bool configure(bool enabled, const std::vector<TypedFilterRule> &rules);
  bool accepts(const Lobby &lobby, const FilterFields *join_fields,
               std::uint32_t ip, std::uint16_t port) const;
  std::string exclusion_reason(const Lobby &lobby,
                               const FilterFields *join_fields,
                               std::uint32_t ip, std::uint16_t port) const;
  const std::vector<CompiledTypedRule> &rules() const { return compiled_; }
  std::uint64_t revision() const { return revision_; }

private:
  bool enabled_ = false;
  std::uint64_t revision_ = 0;
  std::vector<TypedFilterRule> source_;
  std::vector<CompiledTypedRule> compiled_;
};
} // namespace lobbyscreening
