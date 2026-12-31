//===- SDFCondition.h - Expressions in SDF COND records --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_SDFCONDITION_H
#define TALOS_RUNTIME_SDFCONDITION_H

#include "talos/Runtime/SDFSyntax.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdint>
#include <optional>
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
  std::vector<std::string> tokens;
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

  /// Removes white space and comments at the start of `text`.
  static bool skipSpace(Text &text) {
    for (;;) {
      size_t n = 0;
      while (n < text.size() &&
             std::isspace(static_cast<unsigned char>(text[n])))
        ++n;
      text.remove_prefix(n);
      Text start = text.substr(0, 2);
      if (start != "/*" && start != "//")
        return true;
      size_t end = start == "/*" ? text.find("*/", 2) : text.find('\n');
      if (end == Text::npos) {
        text = Text();
        return start == "//";
      }
      text.remove_prefix(end + 2 - (start == "//"));
    }
  }

  /// Takes a number from the start of `text`. White space and comments can
  /// stand between its size, base and digits, and `?` is a digit z (5.7.1).
  static std::string number(Text &text) {
    auto digits = [&](Text allowed) {
      size_t n = 0;
      while (n < text.size() &&
             (allowed.find(static_cast<char>(std::tolower(
                  static_cast<unsigned char>(text[n])))) != Text::npos))
        ++n;
      std::string part;
      for (char c : text.substr(0, n))
        if (c != '_')
          part.push_back(static_cast<char>(
              c == '?' ? 'z' : std::tolower(static_cast<unsigned char>(c))));
      text.remove_prefix(n);
      return part;
    };
    std::string result = digits("0123456789_");
    Text rest = text;
    skipSpace(rest);
    if (rest.empty() || rest.front() != '\'' || rest.size() < 2) {
      // A fraction, an exponent or a time unit.
      return result + digits("0123456789_.eabcdfghijklmnopqrstuvwxyz");
    }
    size_t base = 1;
    if (std::tolower(static_cast<unsigned char>(rest[1])) == 's')
      ++base;
    char letter = base < rest.size()
                      ? static_cast<char>(std::tolower(
                            static_cast<unsigned char>(rest[base])))
                      : '\0';
    Text allowed = letter == 'b'   ? "01xz?_"
                   : letter == 'o' ? "01234567xz?_"
                   : letter == 'd' ? "0123456789xz?_"
                   : letter == 'h' ? "0123456789abcdefxz?_"
                                   : "";
    result.push_back('\'');
    if (allowed.empty()) {
      // '0, '1, 'x or 'z.
      text = rest.substr(1);
      return result + digits("01xz?");
    }
    if (base == 2)
      result.push_back('s');
    result.push_back(letter);
    text = rest.substr(base + 1);
    skipSpace(text);
    return result + digits(allowed);
  }

  bool lex(Text text) {
    while (skipSpace(text)) {
      if (text.empty())
        return true;
      if (tokens.size() >= 4096)
        return false;
      if (std::isdigit(static_cast<unsigned char>(text.front())) ||
          text.front() == '\'') {
        tokens.push_back(number(text));
        continue;
      }
      size_t n;
      if (text.front() == '\\') {
        n = text.find_first_of(" \n\r\t");
      } else {
        constexpr Text ends = " \n\r\t()[]{}?:,!~&|^=<>+-*/%'";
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
      tokens.emplace_back(text.substr(0, n));
      text.remove_prefix(tokens.back().size());
    }
    return false;
  }

  /// Adds the text of `node`, in which white space separates the atoms.
  static bool spell(const syntax::SDFNode &node, std::string &text) {
    if (node.kind == syntax::SDFNode::Kind::String)
      return false;
    if (node.kind == syntax::SDFNode::Kind::Atom) {
      text += node.text;
      text.push_back(' ');
      return true;
    }
    text.push_back('(');
    // The SDF reader also accepts a binary operator before its operands.
    const auto &args = node.children;
    const bool prefix = args.size() == 3 && precedence(args[0].text) &&
                        !precedence(args[1].text);
    for (size_t i = 0; i != args.size(); ++i)
      if (!spell(args[prefix && i < 2 ? 1 - i : i], text))
        return false;
    text.push_back(')');
    return true;
  }

  Text peek() const {
    return cursor < tokens.size() ? Text(tokens[cursor]) : Text{};
  }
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

  /// The binary digits of `digits` in `base`, the highest first.
  static std::string binary(Text digits, unsigned base) {
    std::string bits;
    if (base != 10) {
      const int width = base == 2 ? 1 : base == 8 ? 3 : 4;
      for (char c : digits)
        for (int bit = width - 1; bit >= 0; --bit) {
          int value = c <= '9' ? c - '0' : c - 'a' + 10;
          bits.push_back(c == 'x' || c == 'z' ? c
                         : (value >> bit) & 1 ? '1'
                                              : '0');
        }
      return bits;
    }
    // Halve the decimal number until nothing is left.
    std::string number(digits);
    while (number.find_first_not_of('0') != std::string::npos) {
      int rest = 0;
      for (char &c : number) {
        int value = rest * 10 + (c - '0');
        c = static_cast<char>('0' + value / 2);
        rest = value % 2;
      }
      number.erase(0, std::min(number.find_first_not_of('0'), number.size()));
      bits.insert(bits.begin(), static_cast<char>('0' + rest));
    }
    return bits.empty() ? "0" : bits;
  }

  /// An operand. SDF can write a constant with or without a base, so an integer
  /// is compared by its value, in binary digits with x and z.
  static std::string operand(Text word) {
    if (word.front() == '\\')
      return "id:" + std::string(word.substr(1));
    if (!std::isdigit(static_cast<unsigned char>(word.front())) &&
        word.front() != '\'')
      return "id:" + std::string(word);
    Text digits = word;
    unsigned base = 10, width = 0;
    bool isSigned = false;
    if (size_t quote = digits.find('\''); quote != Text::npos) {
      std::from_chars(digits.data(), digits.data() + quote, width);
      digits.remove_prefix(quote + 1);
      if (!digits.empty() && digits.front() == 's') {
        isSigned = true;
        digits.remove_prefix(1);
      }
      Text letters = "bohd";
      if (!digits.empty() && letters.find(digits.front()) != Text::npos) {
        base = digits.front() == 'b'   ? 2
               : digits.front() == 'o' ? 8
               : digits.front() == 'h' ? 16
                                       : 10;
        digits.remove_prefix(1);
      }
    }
    if (digits.empty() || width > maxWidth || digits.size() > maxWidth)
      return "literal:" + std::string(word);
    std::string bits;
    if (digits == "x" || digits == "z")
      bits = digits;
    else if (base == 10 &&
             (digits.size() > 1024 ||
              digits.find_first_not_of("0123456789") != Text::npos))
      return "literal:" + std::string(word);
    else
      bits = binary(digits, base);
    if (width != 0) {
      // An x or z in the highest digit fills the bits above it (5.7.1).
      if (bits.size() < width)
        bits.insert(0, width - bits.size(),
                    bits[0] == 'x' || bits[0] == 'z' ? bits[0] : '0');
      bits.erase(0, bits.size() - width);
    }
    // The sign bit of a signed literal counts (5.7.1).
    return "value:" + canonical(bits, isSigned && width != 0);
  }

  /// Without the highest digits that only extend the number.
  static std::string canonical(std::string bits, bool isSigned) {
    const bool negative = isSigned && bits[0] == '1' &&
                          bits.find_first_of("xz") == std::string::npos;
    if (negative) {
      size_t last = bits.rfind('1');
      for (size_t i = 0; i != last; ++i)
        bits[i] = bits[i] == '1' ? '0' : '1';
    }
    size_t first = 0;
    while (first + 1 < bits.size() && bits[first] != '1' &&
           bits[first + 1] == bits[first])
      ++first;
    if (first + 1 < bits.size() && bits[first] == '0' && bits[first + 1] == '1')
      ++first;
    return (negative ? "-" : "") + bits.substr(first);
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
      const std::string op = tokens[cursor++];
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
  static constexpr unsigned maxWidth = 1 << 16;

  /// The value of a constant with these binary digits, as sourceText needs it.
  static std::string constant(std::string bits, bool isSigned) {
    return bits.empty() ? "" : "value:" + canonical(std::move(bits), isSigned);
  }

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
    std::string text;
    const auto &args = record.children;
    size_t start = args.size() > 2 + trailing &&
                           args[1].kind == syntax::SDFNode::Kind::String
                       ? 2
                       : 1;
    for (size_t i = start; i + trailing < args.size(); ++i)
      if (!spell(args[i], text))
        return {};
    if (parser.lex(text) && parser.expression(0, 0) &&
        parser.cursor == parser.tokens.size())
      return std::move(parser.result);
    return {};
  }

  // A condition of the source in one string, a line for each token. A name of a
  // constant also carries its value after a tab: SDF can give either. `valueOf`
  // gives that value (constant) or an empty string.
  template <typename ValueOf>
  static std::string sourceText(Text text, ValueOf valueOf) {
    std::string lines;
    for (const std::string &token : guard(text)) {
      if (!lines.empty())
        lines.push_back('\n');
      lines += token;
      if (token.compare(0, 3, "id:") == 0)
        if (std::string value = valueOf(Text(token).substr(3)); !value.empty())
          lines += "\t" + value;
    }
    return lines;
  }

  template <typename Current>
  static bool matches(Text source, const Expression &condition,
                      Current current) {
    if (source.empty() || condition.empty())
      return false;
    for (const std::string &token : condition) {
      if (source.empty())
        return false;
      Text line = source.substr(0, source.find('\n'));
      source.remove_prefix(std::min(line.size() + 1, source.size()));
      size_t tab = line.find('\t');
      Text name = line.substr(0, tab);
      if (name == token)
        continue;
      if (tab == Text::npos)
        return false;
      auto changed = current(name.substr(3));
      if ((changed ? Text(*changed) : line.substr(tab + 1)) != token)
        return false;
    }
    return source.empty();
  }
  static bool matches(Text source, const Expression &condition) {
    return matches(source, condition,
                   [](Text) { return std::optional<std::string>(); });
  }
};

} // namespace talos::sdf

#endif
