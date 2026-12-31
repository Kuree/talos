//===- SDFCondition.h - Expressions in SDF COND records --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_SDFCONDITION_H
#define TALOS_RUNTIME_SDFCONDITION_H

#include "talos/Runtime/SDFSyntax.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace talos::sdf {

// The one reader of conditions: of COND, SCOND and CCOND in an SDF file, at
// startup and during simulation, and of the conditions in the source.
// Compare trees in postfix order (32.4.1). Operand order, selects, and
// operator arity are significant. Parentheses only affect the parse.
// The precedence of the path operators in Table 30-1 follows 11.3.2.
class PathCondition {
  using Text = std::string_view;
  std::vector<Text> tokens;
  size_t cursor = 0;
  std::vector<std::string> result;

  static unsigned precedence(Text op) {
    if (op == "||")
      return 1;
    if (op == "&&")
      return 2;
    if (op == "|")
      return 3;
    if (op == "^" || op == "~^" || op == "^~")
      return 4;
    if (op == "&")
      return 5;
    if (op == "==" || op == "!=" || op == "===" || op == "!==")
      return 6;
    if (op == ">" || op == "<" || op == ">=" || op == "<=")
      return 7;
    if (op == "+" || op == "-")
      return 8;
    if (op == "*" || op == "/" || op == "%")
      return 9;
    return 0;
  }

  bool lex(Text text) {
    while (!text.empty()) {
      if (tokens.size() >= 4096)
        return false;
      if (std::isspace(static_cast<unsigned char>(text.front()))) {
        text.remove_prefix(1);
        continue;
      }
      if (text.substr(0, 2) == "/*") {
        size_t end = text.find("*/", 2);
        if (end == Text::npos)
          return false;
        text.remove_prefix(end + 2);
        continue;
      }
      if (text.substr(0, 2) == "//") {
        size_t end = text.find('\n');
        if (end == Text::npos)
          break;
        text.remove_prefix(end);
        continue;
      }
      size_t n;
      if (text.front() == '\\') {
        n = text.find_first_of(" \n\r\t");
      } else {
        constexpr Text ends = " \n\r\t()[]{}?:,!~&|^=<>+-*/%";
        n = text.find_first_of(ends);
        while (n != 0 && n != Text::npos && text.substr(n, 2) == "::")
          n = text.find_first_of(ends, n + 2);
        if (!n) {
          n = 1;
          for (Text op : {"===", "!==", "==", "!=", "&&", "||", "^~", "~^",
                          "~&", "~|", "<=", ">="})
            if (text.substr(0, op.size()) == op) {
              n = op.size();
              break;
            }
        }
      }
      auto token = text.substr(0, n);
      tokens.push_back(token);
      text.remove_prefix(token.size());
    }
    return true;
  }

  bool lex(const syntax::SDFNode &node) {
    if (node.kind != syntax::SDFNode::Kind::List)
      return node.kind == syntax::SDFNode::Kind::Atom && lex(node.text);
    tokens.push_back("(");
    // The SDF reader also accepts a binary operator before its operands.
    const auto &args = node.children;
    if (args.size() == 3 && precedence(args[0].text) &&
        !precedence(args[1].text)) {
      if (!lex(args[1]) || !lex(args[0]) || !lex(args[2]))
        return false;
    } else {
      for (const auto &child : args)
        if (!lex(child))
          return false;
    }
    tokens.push_back(")");
    return true;
  }

  Text peek() const { return cursor < tokens.size() ? tokens[cursor] : Text{}; }
  bool take(Text op) {
    if (peek() != op)
      return false;
    ++cursor;
    return true;
  }
  void operation(Text arity, Text op) {
    result.emplace_back(arity);
    result.back().append(op == "^~" ? "~^" : op);
  }

  // SDF single-bit constants may be bare or based. Compare the value of
  // an integer operand, retaining X and Z separately.
  static std::string operand(Text word) {
    if (word.front() == '\\')
      return "id:" + std::string(word.substr(1));
    if (!std::isdigit(static_cast<unsigned char>(word.front())) &&
        word.front() != '\'')
      return "id:" + std::string(word);
    std::string number;
    for (unsigned char c : word)
      if (c != '_')
        number.push_back(std::tolower(c));
    Text digits = number;
    int base = 10;
    size_t quote = digits.find('\'');
    unsigned width = 0;
    bool isSigned = false;
    if (quote != Text::npos) {
      std::from_chars(digits.data(), digits.data() + quote, width);
      digits.remove_prefix(quote + 1);
      if (digits.size() > 1 && digits.front() == 's') {
        isSigned = true;
        digits.remove_prefix(1);
      }
      if (digits.size() > 1) {
        switch (digits.front()) {
        case 'b':
          base = 2;
          break;
        case 'h':
          base = 16;
          break;
        case 'o':
          base = 8;
          break;
        case 'd':
          break;
        default:
          return "literal:" + number;
        }
        digits.remove_prefix(1);
      }
      if (digits == "x" || digits == "z")
        return "value:" + std::string(digits);
    }
    uint64_t value;
    auto parsed = std::from_chars(digits.data(), digits.data() + digits.size(),
                                  value, base);
    if (parsed.ec == std::errc() &&
        parsed.ptr == digits.data() + digits.size()) {
      if (width != 0 && width < 64)
        value &= (uint64_t{1} << width) - 1;
      // The sign bit of a signed literal counts (5.7.1).
      if (isSigned && width != 0 && width <= 64 && (value >> (width - 1)) != 0)
        return "value:-" + std::to_string((width == 64 ? 0 : uint64_t{1}
                                                                 << width) -
                                          value);
      return "value:" + std::to_string(value);
    }
    return "literal:" + number;
  }

  bool expression(unsigned minimum, unsigned depth) {
    if (depth > 256)
      return false;
    auto sub = [&] { return expression(0, depth + 1); };
    Text op = peek();
    if (take("(")) {
      if (!sub() || !take(")"))
        return false;
    } else if (take("{")) {
      if (!sub())
        return false;
      unsigned count = 1;
      if (peek() == "{") {
        if (!sub())
          return false;
        result.emplace_back("repeat");
      } else {
        while (take(",")) {
          if (!sub())
            return false;
          ++count;
        }
        result.push_back("concat:" + std::to_string(count));
      }
      if (!take("}"))
        return false;
    } else if (take("!") || take("~") || take("&") || take("|") || take("^") ||
               take("~^") || take("^~") || take("~&") || take("~|") ||
               take("-") || take("+")) {
      if (!expression(10, depth + 1))
        return false;
      operation("unary:", op);
    } else {
      if (op.empty() || precedence(op) || op.find_first_of(")]},?:[=") == 0)
        return false;
      result.push_back(operand(op));
      ++cursor;
    }
    while (take("[")) {
      if (!sub())
        return false;
      bool range = take(":");
      if ((range && !sub()) || !take("]"))
        return false;
      result.emplace_back(range ? "part" : "bit");
    }
    while (unsigned priority = precedence(peek())) {
      if (priority < minimum)
        break;
      op = tokens[cursor++];
      if (!expression(priority + 1, depth + 1))
        return false;
      operation("binary:", op);
    }
    if (!minimum && take("?")) {
      if (!sub() || !take(":") || !sub())
        return false;
      result.emplace_back("conditional");
    }
    return true;
  }

public:
  using Expression = std::vector<std::string>;
  static Expression guard(Text text) {
    PathCondition parser;
    if (parser.lex(text) && parser.expression(0, 0) &&
        parser.cursor == parser.tokens.size())
      return std::move(parser.result);
    return {};
  }
  // The condition of a record: all between its keyword, or the name after
  // that, and the last `trailing` children.
  static Expression condition(const syntax::SDFNode &record,
                              size_t trailing = 1) {
    PathCondition parser;
    const auto &args = record.children;
    size_t start = args.size() > 2 + trailing &&
                           args[1].kind == syntax::SDFNode::Kind::String
                       ? 2
                       : 1;
    for (size_t i = start; i + trailing < args.size(); ++i)
      if (!parser.lex(args[i]))
        return {};
    if (parser.expression(0, 0) && parser.cursor == parser.tokens.size())
      return std::move(parser.result);
    return {};
  }

  // A condition of the source in one string, a line for each token. A name of a
  // constant also carries its value after a tab: SDF can give either.
  template <typename ValueOf>
  static std::string sourceText(Text text, ValueOf valueOf) {
    std::string lines;
    for (const std::string &token : guard(text)) {
      if (!lines.empty())
        lines.push_back('\n');
      lines += token;
      if (token.compare(0, 3, "id:") == 0)
        if (std::string value = valueOf(Text(token).substr(3)); !value.empty())
          lines += "\tvalue:" + value;
    }
    return lines;
  }

  static bool matches(Text source, const Expression &condition) {
    if (source.empty() || condition.empty())
      return false;
    for (const std::string &token : condition) {
      if (source.empty())
        return false;
      Text line = source.substr(0, source.find('\n'));
      source.remove_prefix(std::min(line.size() + 1, source.size()));
      size_t tab = line.find('\t');
      if (line.substr(0, tab) != token &&
          (tab == Text::npos || line.substr(tab + 1) != token))
        return false;
    }
    return source.empty();
  }
};

} // namespace talos::sdf

#endif
