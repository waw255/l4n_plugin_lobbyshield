#include "core/type_filter.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <stdexcept>

namespace lobbyscreening {
struct FilterExpressionNode {
  enum Kind {
    Field,
    String,
    Number,
    Boolean,
    Not,
    And,
    Or,
    Compare,
    Function
  } kind = Field;
  std::string text;
  double number = 0;
  std::vector<std::shared_ptr<const FilterExpressionNode>> args;
};
namespace {
using Node = FilterExpressionNode;
using Ptr = std::shared_ptr<const Node>;
std::string canonical(std::string s) {
  for (auto &c : s) {
    if (c == ':' || c == '/')
      c = '.';
    else if (c >= 'A' && c <= 'Z')
      c += 32;
  }
  return s;
}
struct Parser {
  const std::string &input;
  std::size_t pos = 0, nodes = 0, depth = 0;
  [[noreturn]] void fail(const char *reason) const {
    throw std::runtime_error("第 " + std::to_string(pos + 1) + " 字节：" +
                             reason);
  }
  void space() {
    while (pos < input.size() &&
           std::isspace(static_cast<unsigned char>(input[pos])))
      ++pos;
  }
  bool take(const char *s) {
    space();
    const std::string token = s;
    if (input.compare(pos, token.size(), token))
      return false;
    pos += token.size();
    return true;
  }
  Ptr make(Node::Kind kind, std::string text = {}, std::vector<Ptr> args = {}) {
    if (++nodes > 512)
      fail("表达式过于复杂");
    auto n = std::make_shared<Node>();
    n->kind = kind;
    n->text = std::move(text);
    n->args = std::move(args);
    return n;
  }
  Ptr expression() {
    auto n = conjunction();
    while (take("||"))
      n = make(Node::Or, {}, {n, conjunction()});
    return n;
  }
  Ptr conjunction() {
    auto n = comparison();
    while (take("&&"))
      n = make(Node::And, {}, {n, comparison()});
    return n;
  }
  Ptr comparison() {
    auto n = unary();
    for (const char *op : {"==", "!=", "<=", ">=", "<", ">"})
      if (take(op))
        return make(Node::Compare, op, {n, unary()});
    return n;
  }
  Ptr unary() {
    if (++depth > 32)
      fail("括号嵌套过深");
    Ptr n;
    if (take("!"))
      n = make(Node::Not, {}, {unary()});
    else
      n = primary();
    --depth;
    return n;
  }
  std::string segment() {
    space();
    if (take("<")) {
      auto start = pos;
      while (pos < input.size() && input[pos] != '>')
        ++pos;
      if (pos == input.size() || pos == start)
        fail("特殊字段应写为 <字段名>");
      auto s = input.substr(start, pos - start);
      ++pos;
      return s;
    }
    auto start = pos;
    if (pos == input.size() ||
        !(std::isalpha(static_cast<unsigned char>(input[pos])) ||
          input[pos] == '_' || static_cast<unsigned char>(input[pos]) >= 128))
      fail("需要字段、常量或括号");
    while (pos < input.size() &&
           (std::isalnum(static_cast<unsigned char>(input[pos])) ||
            input[pos] == '_' || static_cast<unsigned char>(input[pos]) >= 128))
      ++pos;
    return input.substr(start, pos - start);
  }
  Ptr primary() {
    space();
    if (take("(")) {
      auto n = expression();
      if (!take(")"))
        fail("缺少右括号");
      return n;
    }
    if (pos < input.size() && (input[pos] == '\"' || input[pos] == '\'')) {
      const char quote = input[pos++];
      std::string value;
      while (pos < input.size() && input[pos] != quote) {
        char c = input[pos++];
        if (c == '\\') {
          if (pos == input.size())
            fail("字符串转义不完整");
          c = input[pos++];
          if (c == 'n')
            c = '\n';
          else if (c == 't')
            c = '\t';
          else if (c == 'r')
            c = '\r';
          else if (c != '\\' && c != '\"' && c != '\'')
            fail("不支持的转义");
        }
        value += c;
      }
      if (pos == input.size())
        fail("字符串未结束");
      ++pos;
      return make(Node::String, std::move(value));
    }
    if (pos < input.size() &&
        (std::isdigit(static_cast<unsigned char>(input[pos])) ||
         input[pos] == '-' || input[pos] == '+')) {
      const auto start = pos;
      char *end = nullptr;
      const double v = std::strtod(input.c_str() + pos, &end);
      if (end == input.c_str() + pos || !std::isfinite(v))
        fail("无效数字");
      pos = static_cast<std::size_t>(end - input.c_str());
      auto n = std::const_pointer_cast<Node>(
          make(Node::Number, input.substr(start, pos - start)));
      n->number = v;
      return n;
    }
    auto name = segment();
    if (take("(")) {
      if (name != "contains" && name != "starts_with" && name != "ends_with" &&
          name != "exists")
        fail("不支持的函数");
      std::vector<Ptr> args;
      args.push_back(expression());
      if (take(","))
        args.push_back(expression());
      if (!take(")") || args.size() != (name == "exists" ? 1u : 2u))
        fail("函数参数数量不符");
      return make(Node::Function, name, std::move(args));
    }
    if (name == "true" || name == "false")
      return make(Node::Boolean, name);
    while (take("."))
      name += '.' + segment();
    return make(Node::Field, canonical(name));
  }
  Ptr parse() {
    if (input.size() > 8192)
      fail("表达式过长");
    space();
    Ptr n;
    if (input.compare(pos, 2, "if") == 0 && pos + 2 < input.size() &&
        (input[pos + 2] == '(' ||
         std::isspace(static_cast<unsigned char>(input[pos + 2])))) {
      pos += 2;
      if (!take("("))
        fail("if 后需要括号");
      n = expression();
      if (!take(")"))
        fail("if 缺少右括号");
    } else
      n = expression();
    space();
    if (pos != input.size())
      fail("不支持的符号或多余内容");
    return n;
  }
};
struct Value {
  enum Kind { Missing, Text, Numeric, Bool } kind = Missing;
  std::string text;
  double number = 0;
  bool boolean = false;
};
Value boolean(bool b) {
  Value v;
  v.kind = Value::Bool;
  v.boolean = b;
  return v;
}
FilterTruth truth(const Value &v) {
  if (v.kind == Value::Bool)
    return v.boolean ? FilterTruth::True : FilterTruth::False;
  if (v.kind == Value::Numeric)
    return v.number != 0 ? FilterTruth::True : FilterTruth::False;
  return FilterTruth::Unknown;
}
bool numeric(const Value &v, double &result) {
  if (v.kind == Value::Numeric) {
    result = v.number;
    return true;
  }
  if (v.kind != Value::Text || v.text.empty())
    return false;
  char *end = nullptr;
  result = std::strtod(v.text.c_str(), &end);
  return end == v.text.c_str() + v.text.size() && std::isfinite(result);
}
Value evaluate(const Ptr &n, const FilterFields &fields, bool available) {
  if (n->kind == Node::Field) {
    if (available)
      for (const auto &f : fields)
        if (canonical(f.first) == n->text) {
          Value v;
          v.kind = Value::Text;
          v.text = f.second;
          return v;
        }
    return {};
  }
  if (n->kind == Node::String) {
    Value v;
    v.kind = Value::Text;
    v.text = n->text;
    return v;
  }
  if (n->kind == Node::Number) {
    Value v;
    v.kind = Value::Numeric;
    v.number = n->number;
    return v;
  }
  if (n->kind == Node::Boolean)
    return boolean(n->text == "true");
  const auto a = evaluate(n->args[0], fields, available);
  const auto at = truth(a);
  if (n->kind == Node::Not)
    return at == FilterTruth::Unknown ? Value{}
                                      : boolean(at == FilterTruth::False);
  if (n->kind == Node::And || n->kind == Node::Or) {
    if (n->kind == Node::And && at == FilterTruth::False)
      return boolean(false);
    if (n->kind == Node::Or && at == FilterTruth::True)
      return boolean(true);
    const auto bt = truth(evaluate(n->args[1], fields, available));
    if (n->kind == Node::And) {
      if (bt == FilterTruth::False)
        return boolean(false);
      if (at == FilterTruth::True && bt == FilterTruth::True)
        return boolean(true);
    } else {
      if (bt == FilterTruth::True)
        return boolean(true);
      if (at == FilterTruth::False && bt == FilterTruth::False)
        return boolean(false);
    }
    return {};
  }
  if (n->kind == Node::Function && n->text == "exists")
    return available ? boolean(a.kind != Value::Missing) : Value{};
  const auto b = evaluate(n->args[1], fields, available);
  if (a.kind == Value::Missing || b.kind == Value::Missing)
    return {};
  if (n->kind == Node::Function) {
    if (a.kind != Value::Text || b.kind != Value::Text)
      return {};
    if (n->text == "contains")
      return boolean(a.text.find(b.text) != std::string::npos);
    if (n->text == "starts_with")
      return boolean(a.text.compare(0, b.text.size(), b.text) == 0);
    return boolean(a.text.size() >= b.text.size() &&
                   a.text.compare(a.text.size() - b.text.size(), b.text.size(),
                                  b.text) == 0);
  }
  int cmp = 0;
  if (a.kind == Value::Numeric || b.kind == Value::Numeric) {
    double x, y;
    if (!numeric(a, x) || !numeric(b, y))
      return {};
    cmp = x < y ? -1 : x > y ? 1 : 0;
  } else if (a.kind == Value::Text && b.kind == Value::Text)
    cmp = a.text.compare(b.text);
  else if (a.kind == Value::Bool && b.kind == Value::Bool)
    cmp = static_cast<int>(a.boolean) - static_cast<int>(b.boolean);
  else
    return {};
  return boolean(n->text == "=="   ? cmp == 0
                 : n->text == "!=" ? cmp != 0
                 : n->text == "<"  ? cmp < 0
                 : n->text == ">"  ? cmp > 0
                 : n->text == "<=" ? cmp <= 0
                                   : cmp >= 0);
}
} // namespace
bool FilterExpression::compile(const std::string &text) {
  root_.reset();
  error_.clear();
  try {
    root_ = Parser{text}.parse();
    return true;
  } catch (const std::exception &e) {
    error_ = e.what();
    return false;
  }
}
FilterTruth FilterExpression::evaluate(const FilterFields &fields,
                                       bool available) const {
  return root_ ? truth(lobbyscreening::evaluate(root_, fields, available))
               : FilterTruth::Unknown;
}
bool TypedFilterSet::configure(bool enabled,
                               const std::vector<TypedFilterRule> &rules) {
  if (enabled == enabled_ && rules == source_)
    return false;
  enabled_ = enabled;
  source_ = rules;
  compiled_.clear();
  ++revision_;
  for (const auto &rule : rules) {
    CompiledTypedRule out;
    out.rule = rule;
    if (rule.type == FilterType::Ip) {
      auto text = rule.text;
      const bool port = text.find(':') != std::string::npos;
      if (!parse_ipv4_endpoint(port ? text : text + ":1", out.ip, out.port))
        out.error = "请输入有效 IPv4 或 IPv4:端口";
      if (!port)
        out.port = 0;
    } else if (!out.expression.compile(rule.text))
      out.error = out.expression.error();
    compiled_.push_back(std::move(out));
  }
  return true;
}
bool TypedFilterSet::accepts(const Lobby &lobby, const FilterFields *joins,
                             std::uint32_t ip, std::uint16_t port) const {
  return exclusion_reason(lobby, joins, ip, port).empty();
}
std::string TypedFilterSet::exclusion_reason(const Lobby &lobby,
                                             const FilterFields *joins,
                                             std::uint32_t ip,
                                             std::uint16_t port) const {
  if (!enabled_)
    return {};
  static const FilterFields empty;
  for (const auto &c : compiled_) {
    if (!c.rule.enabled || !c.error.empty())
      continue;
    if (c.rule.type == FilterType::Ip) {
      if (ip && c.ip == ip && (!c.port || c.port == port))
        return "命中 IP 排除规则：" + c.rule.text;
    } else if (c.expression.evaluate(c.rule.type == FilterType::Metadata
                                         ? lobby.metadata
                                     : joins ? *joins
                                             : empty,
                                     c.rule.type == FilterType::Metadata ||
                                         joins) != FilterTruth::False)
      continue;
    else
      return std::string(c.rule.type == FilterType::Metadata
                             ? "不满足大厅元数据规则："
                             : "不满足服务器加入数据规则：") +
             c.rule.text;
  }
  return {};
}
} // namespace lobbyscreening
