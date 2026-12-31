//===- SDFSyntax.h - Standard Delay Format syntax reader --------*- C++ -*-===//

#ifndef TALOS_RUNTIME_SDFSYNTAX_H
#define TALOS_RUNTIME_SDFSYNTAX_H

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace talos::sdf::syntax {

// IEEE 1800-2023 32.9 (LRM lines 61498–61503) reads the named file
// into the design. Keep file syntax independent of elaboration and delay
// matching so a file chosen during simulation uses the same grammar.
struct SDFNode {
  enum class Kind { Atom, String, List } kind = Kind::Atom;
  std::string text;
  std::vector<SDFNode> children;
  unsigned line = 1;
  unsigned column = 1;
};

/// Spell a byte limit the way its diagnostics name it, e.g. "64 MiB".
inline std::string formatByteLimit(uint64_t bytes) {
  constexpr uint64_t mebibyte = 1024 * 1024;
  if (bytes && bytes % mebibyte == 0)
    return std::to_string(bytes / mebibyte) + " MiB";
  return std::to_string(bytes) + "-byte";
}

class SDFParser {
public:
  using Diagnostic =
      std::function<void(unsigned line, unsigned column, std::string_view)>;

  SDFParser(std::string_view input, uint64_t maxInputBytes,
            Diagnostic diagnostic)
      : input(input), maxInputBytes(maxInputBytes),
        diagnostic(std::move(diagnostic)) {}

  std::optional<SDFNode> parse() {
    if (input.size() > maxInputBytes) {
      error(1, 1,
            "SDF input exceeds the supported " +
                formatByteLimit(maxInputBytes) + " limit");
      return std::nullopt;
    }
    skipTrivia();
    std::optional<SDFNode> result = parseNode();
    skipTrivia();
    if (result && cursor != input.size())
      error(line, column, "unexpected text after DELAYFILE");
    return failed ? std::nullopt : result;
  }

private:
  void error(unsigned errorLine, unsigned errorColumn,
             std::string_view message) {
    diagnostic(errorLine, errorColumn, message);
    failed = true;
  }

  char peek(size_t offset = 0) const {
    return cursor + offset < input.size() ? input[cursor + offset] : '\0';
  }

  char consume() {
    char value = peek();
    if (!value)
      return value;
    ++cursor;
    if (value == '\n') {
      ++line;
      column = 1;
    } else {
      ++column;
    }
    return value;
  }

  void skipTrivia() {
    while (true) {
      while (std::isspace(static_cast<unsigned char>(peek())))
        consume();
      if (peek() == '/' && peek(1) == '/') {
        while (peek() && consume() != '\n')
          ;
        continue;
      }
      if (peek() == '/' && peek(1) == '*') {
        unsigned startLine = line;
        unsigned startColumn = column;
        consume();
        consume();
        while (peek() && !(peek() == '*' && peek(1) == '/'))
          consume();
        if (!peek()) {
          error(startLine, startColumn, "unterminated block comment");
          return;
        }
        consume();
        consume();
        continue;
      }
      break;
    }
  }

  std::optional<SDFNode> parseNode(unsigned depth = 0) {
    constexpr size_t maxNodes = 1'000'000;
    if (++nodes > maxNodes) {
      error(line, column, "SDF input exceeds the supported node limit");
      return std::nullopt;
    }
    skipTrivia();
    unsigned startLine = line;
    unsigned startColumn = column;
    if (!peek()) {
      error(startLine, startColumn, "expected SDF form");
      return std::nullopt;
    }
    if (peek() == '(') {
      constexpr unsigned maxNestingDepth = 64;
      if (depth == maxNestingDepth) {
        error(startLine, startColumn,
              "SDF nesting exceeds the supported limit of 64 lists");
        return std::nullopt;
      }
      consume();
      SDFNode result{SDFNode::Kind::List, {}, {}, startLine, startColumn};
      skipTrivia();
      while (peek() && peek() != ')') {
        std::optional<SDFNode> child = parseNode(depth + 1);
        if (!child)
          return std::nullopt;
        result.children.push_back(std::move(*child));
        skipTrivia();
      }
      if (peek() != ')') {
        error(startLine, startColumn, "unterminated SDF list");
        return std::nullopt;
      }
      consume();
      return result;
    }
    if (peek() == '"') {
      consume();
      std::string value;
      while (peek() && peek() != '"') {
        char current = consume();
        if (current == '\\' && peek())
          current = consume();
        value.push_back(current);
      }
      if (peek() != '"') {
        error(startLine, startColumn, "unterminated SDF string");
        return std::nullopt;
      }
      consume();
      return SDFNode{
          SDFNode::Kind::String, std::move(value), {}, startLine, startColumn};
    }
    std::string value;
    while (peek() && !std::isspace(static_cast<unsigned char>(peek())) &&
           peek() != '(' && peek() != ')') {
      if (peek() == '/' && (peek(1) == '*' || peek(1) == '/'))
        break;
      // An escaped delimiter is part of the name (IEEE 1497 3.2.5).
      if (peek() == '\\' && peek(1))
        value.push_back(consume());
      value.push_back(consume());
    }
    if (value.empty()) {
      error(startLine, startColumn, "expected SDF token");
      return std::nullopt;
    }
    return SDFNode{
        SDFNode::Kind::Atom, std::move(value), {}, startLine, startColumn};
  }

  std::string_view input;
  uint64_t maxInputBytes;
  Diagnostic diagnostic;
  size_t cursor = 0;
  unsigned line = 1;
  unsigned column = 1;
  bool failed = false;
  size_t nodes = 0;
};

} // namespace talos::sdf::syntax

#endif
