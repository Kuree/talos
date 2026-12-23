//===- VPIDecompile.cpp - Expression decompilation ------------------------===//
//
// Expression decompilation (source spelling) and vpi_get_str.
//
//===----------------------------------------------------------------------===//

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include "VPIShared.h"

#include "ProcessShared.h"
#include "VPIHandleToken.h"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace talos::runtime::vpi;

// IEEE 1800-2023 Annex B, Table B.1, in byte order.
static constexpr std::string_view reservedKeywords[] = {
    "accept_on",
    "alias",
    "always",
    "always_comb",
    "always_ff",
    "always_latch",
    "and",
    "assert",
    "assign",
    "assume",
    "automatic",
    "before",
    "begin",
    "bind",
    "bins",
    "binsof",
    "bit",
    "break",
    "buf",
    "bufif0",
    "bufif1",
    "byte",
    "case",
    "casex",
    "casez",
    "cell",
    "chandle",
    "checker",
    "class",
    "clocking",
    "cmos",
    "config",
    "const",
    "constraint",
    "context",
    "continue",
    "cover",
    "covergroup",
    "coverpoint",
    "cross",
    "deassign",
    "default",
    "defparam",
    "design",
    "disable",
    "dist",
    "do",
    "edge",
    "else",
    "end",
    "endcase",
    "endchecker",
    "endclass",
    "endclocking",
    "endconfig",
    "endfunction",
    "endgenerate",
    "endgroup",
    "endinterface",
    "endmodule",
    "endpackage",
    "endprimitive",
    "endprogram",
    "endproperty",
    "endsequence",
    "endspecify",
    "endtable",
    "endtask",
    "enum",
    "event",
    "eventually",
    "expect",
    "export",
    "extends",
    "extern",
    "final",
    "first_match",
    "for",
    "force",
    "foreach",
    "forever",
    "fork",
    "forkjoin",
    "function",
    "generate",
    "genvar",
    "global",
    "highz0",
    "highz1",
    "if",
    "iff",
    "ifnone",
    "ignore_bins",
    "illegal_bins",
    "implements",
    "implies",
    "import",
    "incdir",
    "include",
    "initial",
    "inout",
    "input",
    "inside",
    "instance",
    "int",
    "integer",
    "interconnect",
    "interface",
    "intersect",
    "join",
    "join_any",
    "join_none",
    "large",
    "let",
    "liblist",
    "library",
    "local",
    "localparam",
    "logic",
    "longint",
    "macromodule",
    "matches",
    "medium",
    "modport",
    "module",
    "nand",
    "negedge",
    "nettype",
    "new",
    "nexttime",
    "nmos",
    "nor",
    "noshowcancelled",
    "not",
    "notif0",
    "notif1",
    "null",
    "or",
    "output",
    "package",
    "packed",
    "parameter",
    "pmos",
    "posedge",
    "primitive",
    "priority",
    "program",
    "property",
    "protected",
    "pull0",
    "pull1",
    "pulldown",
    "pullup",
    "pulsestyle_ondetect",
    "pulsestyle_onevent",
    "pure",
    "rand",
    "randc",
    "randcase",
    "randsequence",
    "rcmos",
    "real",
    "realtime",
    "ref",
    "reg",
    "reject_on",
    "release",
    "repeat",
    "restrict",
    "return",
    "rnmos",
    "rpmos",
    "rtran",
    "rtranif0",
    "rtranif1",
    "s_always",
    "s_eventually",
    "s_nexttime",
    "s_until",
    "s_until_with",
    "scalared",
    "sequence",
    "shortint",
    "shortreal",
    "showcancelled",
    "signed",
    "small",
    "soft",
    "solve",
    "specify",
    "specparam",
    "static",
    "string",
    "strong",
    "strong0",
    "strong1",
    "struct",
    "super",
    "supply0",
    "supply1",
    "sync_accept_on",
    "sync_reject_on",
    "table",
    "tagged",
    "task",
    "this",
    "throughout",
    "time",
    "timeprecision",
    "timeunit",
    "tran",
    "tranif0",
    "tranif1",
    "tri",
    "tri0",
    "tri1",
    "triand",
    "trior",
    "trireg",
    "type",
    "typedef",
    "union",
    "unique",
    "unique0",
    "unsigned",
    "until",
    "until_with",
    "untyped",
    "use",
    "uwire",
    "var",
    "vectored",
    "virtual",
    "void",
    "wait",
    "wait_order",
    "wand",
    "weak",
    "weak0",
    "weak1",
    "while",
    "wildcard",
    "wire",
    "with",
    "within",
    "wor",
    "xnor",
    "xor",
};
static_assert([] {
  for (size_t index = 1; index != std::size(reservedKeywords); ++index)
    if (!(reservedKeywords[index - 1] < reservedKeywords[index]))
      return false;
  return true;
}());

// IEEE 1800-2023 5.6 and 5.6.1: a simple identifier is a letter or underscore
// followed by letters, digits, $ and _; a keyword is not an identifier unless
// escaped (5.6.2). Any other declared name needs the escaped form, which ends
// in white space. Escaping every keyword of Table B.1 keeps the spelling an
// identifier under any `begin_keywords version (22.14).
static bool needsEscapedSpelling(std::string_view name) {
  auto start = [](char character) {
    return (character >= 'a' && character <= 'z') ||
           (character >= 'A' && character <= 'Z') || character == '_';
  };
  if (name.empty() || !start(name.front()))
    return true;
  for (char character : name.substr(1))
    if (!start(character) && !(character >= '0' && character <= '9') &&
        character != '$')
      return true;
  return std::binary_search(std::begin(reservedKeywords),
                            std::end(reservedKeywords), name);
}

// The decimal spelling of a known integral constant between 0 and 2^31 - 1.
// IEEE 1800-2023 5.7.1: an unsized decimal literal is a signed integer of at
// least 32 bits; Talos gives it exactly 32. With integerTyped, only a 32-bit
// signed constant is spelled so, keeping the literal's value and type. A
// temporal bound is a non-negative integer constant whose type does not
// matter (16.7, 16.9.2, 16.12.10, 16.12.11, 16.12.13).
static bool decimalConstantSpelling(const talos_rt_context *context,
                                    talos_rt_design_cursor_v1 cursor,
                                    bool integerTyped, std::string &result) {
  VPIFrozenValue value{};
  if (talos_rt_cached_vpi_frozen_value(context, cursor, &value) !=
          TALOS_RT_OK ||
      (value.kindAndFlags & talos::reflection::frozenValueKindMask) !=
          static_cast<uint32_t>(talos::reflection::FrozenValueKind::Packed) ||
      !value.bitWidth)
    return false;
  const uint64_t bytes = (value.bitWidth - 1) / 8 + 1;
  if (bytes > UINT64_MAX / 2 || value.payloadSize != bytes * 2)
    return false;
  if (integerTyped) {
    talos_rt_design_cursor_v1 semantic{};
    talos_rt_design_semantic_type_info_v1 info{};
    if (value.bitWidth != 32 ||
        talos_rt_cached_design_semantic_root(context, cursor, &semantic) !=
            TALOS_RT_OK ||
        talos_rt_cached_design_semantic_type_info(context, semantic, &info) !=
            TALOS_RT_OK ||
        !(info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED))
      return false;
  }
  uint64_t number = 0;
  for (uint64_t byte = 0; byte != bytes; ++byte) {
    if (value.payload[bytes + byte])
      return false; // An unknown bit has no decimal spelling.
    if (!value.payload[byte])
      continue;
    if (byte >= 4)
      return false;
    number |= uint64_t{value.payload[byte]} << (8 * byte);
  }
  if (number > INT32_MAX)
    return false;
  result = std::to_string(number);
  return true;
}

// IEEE 1800-2023 37.59 detail 2: "Each operand and operator shall be
// separated by a single space character." Every decompiler below spells a
// list separator and a range or label colon with one space on each side.
static constexpr std::string_view decompileComma = " , ";
static constexpr std::string_view decompileColon = " : ";

static bool decompileSnapshotScalar(__vpiHandle *handle,
                                    const VPISnapshotValue &value,
                                    std::string &result) {
  if (value.isString) {
    result = "\"";
    for (unsigned char byte : value.string) {
      if (byte == '\\' || byte == '"') {
        result += '\\';
        result += static_cast<char>(byte);
      } else if (byte >= 32 && byte < 127) {
        result += static_cast<char>(byte);
      } else {
        result += '\\';
        result += static_cast<char>('0' + ((byte >> 6) & 7));
        result += static_cast<char>('0' + ((byte >> 3) & 7));
        result += static_cast<char>('0' + (byte & 7));
      }
    }
    result += '"';
    return true;
  }
  if (value.integral) {
    std::string bits;
    if (!formatRadixValue(bits, value.value, value.unknown, value.bitWidth,
                          1)) {
      setError(handle->owner, "could not decompile VPI message value",
               vpiSystem);
      return false;
    }
    talos_rt_design_semantic_type_info_v1 info{};
    if (!value.unsignedIndex && !semanticTypeInfo(handle, value.semantic, info))
      return false;
    result =
        std::to_string(value.bitWidth) +
        ((!value.bitSelection && (info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED))
             ? "'sb"
             : "'b") +
        bits;
    return true;
  }
  if (value.constType == vpiRealConst) {
    double real = 0;
    if (value.bitWidth == 32) {
      const uint32_t bits = value.value[0];
      float shortReal = 0;
      std::memcpy(&shortReal, &bits, sizeof(shortReal));
      real = shortReal;
    } else {
      const uint64_t bits = value.value[0];
      std::memcpy(&real, &bits, sizeof(real));
    }
    if (!std::isfinite(real)) {
      setError(handle->owner, "non-finite real has no literal spelling",
               vpiNotice);
      return false;
    }
    char rendered[32]{};
    const int size = std::snprintf(rendered, sizeof(rendered), "%.17g", real);
    if (size < 0 || static_cast<size_t>(size) >= sizeof(rendered))
      return false;
    result.assign(rendered, static_cast<size_t>(size));
    if (result.find_first_of(".eE") == std::string::npos)
      result += ".0";
    return true;
  }
  setError(handle->owner, "class reference snapshot has no source expression",
           vpiNotice);
  return false;
}

bool vpi::decompileSnapshot(__vpiHandle *handle, const VPISnapshotValue &value,
                            std::string &result) {
  struct Frame {
    const VPISnapshotValue *value;
    size_t next = 0;
    bool opened = false;
  };
  std::vector<Frame> stack{{&value}};
  result.clear();
  while (!stack.empty()) {
    auto &frame = stack.back();
    const auto &node = *frame.value;
    if (!node.readable) {
      setError(handle->owner, "inactive union member has no value expression",
               vpiNotice);
      return false;
    }
    if (node.associative) {
      // A sparse value snapshot has no source spelling for the array's default
      // expression. Do not invent an assignment pattern that changes it.
      setError(handle->owner,
               "associative snapshot has no equivalent source expression",
               vpiNotice);
      return false;
    }
    if (node.exactType == vpiUnionVar) {
      if (!node.tagged || node.activeMember < 0) {
        setError(handle->owner,
                 "union value has no equivalent literal spelling", vpiNotice);
        return false;
      }
      if (frame.opened) {
        stack.pop_back();
        continue;
      }
      bool escaped = needsEscapedSpelling(node.tagName);
      result += escaped ? "tagged \\" : "tagged ";
      result += node.tagName;
      const VPISnapshotValue *active = nullptr;
      for (const auto *child : node.children)
        if (child->name == node.tagName) {
          active = child;
          break;
        }
      if (escaped || active)
        result += ' ';
      if (!active) { // A void tag contains no expression (7.3.2).
        stack.pop_back();
        continue;
      }
      frame.opened = true;
      stack.push_back({active});
      continue;
    }
    const bool pattern = node.opType == vpiAssignmentPatternOp ||
                         (node.variableView && !node.integral &&
                          (node.exactType == vpiStructVar || node.array));
    if (!pattern) {
      std::string scalar;
      if (!decompileSnapshotScalar(handle, node, scalar))
        return false;
      result += scalar;
      stack.pop_back();
      continue;
    }
    if (!frame.opened) {
      result += "'{";
      frame.opened = true;
    }
    if (frame.next == node.children.size()) {
      result += '}';
      stack.pop_back();
      continue;
    }
    if (frame.next)
      result += decompileComma;
    const auto *child = node.children[frame.next++];
    stack.push_back({child});
  }
  return true;
}

// Emit a validated source-expression tree without recursion or reevaluation.
// The original parameter default and the effective parameter value are
// separate objects; decompilation follows only the original occurrence tree.
bool decompileSourceExpression(__vpiHandle *handle, std::string &result) {
  using talos::reflection::findVPISourceOperator;
  struct Pending {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t type = 0;
    uint8_t parentPrecedence = 0;
    bool parenthesizeEqual = false;
    std::string token{};
  };
  auto *context = handle->owner->context;
  auto invalid = [&] {
    setError(handle->owner, "invalid original VPI expression metadata",
             vpiInternal);
    return false;
  };
  TALOS_RT_TRY {
    std::string text;
    bool escapedIdentifier = false;
    auto append = [&](std::string_view token) {
      if (escapedIdentifier && !token.empty()) {
        if (token.front() != ' ')
          text += ' ';
        escapedIdentifier = false;
      }
      text += token;
    };
    auto token = [](std::string spelling) {
      Pending item;
      item.token = std::move(spelling);
      return item;
    };
    std::vector<Pending> pending{
        {handle->cursor, static_cast<uint32_t>(vpiTypeForHandle(handle))}};
    while (!pending.empty()) {
      Pending item = std::move(pending.back());
      pending.pop_back();
      if (!item.type) {
        append(item.token);
        continue;
      }
      if (item.type == vpiParameter) {
        VPIFixedPropertyValue nameProperty{};
        if (talos_rt_cached_vpi_fixed_property(context, item.cursor, vpiName,
                                               &nameProperty) != TALOS_RT_OK ||
            !nameProperty.stringSize || nameProperty.stringSize > SIZE_MAX)
          return invalid();
        std::string_view name(
            reinterpret_cast<const char *>(nameProperty.stringData),
            nameProperty.stringSize);
        bool escape = needsEscapedSpelling(name);
        if (escape)
          append("\\");
        append(name);
        escapedIdentifier = escape;
        continue;
      }
      if (item.type == vpiConstant) {
        VPIFixedPropertyValue classification{};
        if (talos_rt_cached_vpi_fixed_property(context, item.cursor,
                                               vpiConstType, &classification) ==
            TALOS_RT_OK) {
          if (classification.payload == vpiUnboundedConst) {
            append("$");
            continue;
          }
          if (classification.payload == vpiOneStepConst) {
            append("1step");
            continue;
          }
        }
        std::string decimal;
        if (decimalConstantSpelling(context, item.cursor, true, decimal)) {
          append(decimal);
          continue;
        }
        VPIFrozenValue value{};
        talos_rt_design_cursor_v1 semantic{};
        talos_rt_design_semantic_type_info_v1 info{};
        if (talos_rt_cached_vpi_frozen_value(context, item.cursor, &value) !=
            TALOS_RT_OK)
          return invalid();
        if (talos::reflection::isVPIFloatingLiteral(value.kindAndFlags)) {
          append(std::string_view(value.literalSpelling,
                                  value.literalSpellingSize));
          continue;
        }
        if ((value.kindAndFlags & talos::reflection::frozenValueKindMask) !=
                static_cast<uint32_t>(
                    talos::reflection::FrozenValueKind::Packed) ||
            !value.bitWidth ||
            talos_rt_cached_design_semantic_root(context, item.cursor,
                                                 &semantic) != TALOS_RT_OK ||
            talos_rt_cached_design_semantic_type_info(context, semantic,
                                                      &info) != TALOS_RT_OK)
          return invalid();
        const uint64_t bytes = (value.bitWidth - 1) / 8 + 1;
        if (bytes > UINT64_MAX / 2 || value.payloadSize != bytes * 2)
          return invalid();
        append(std::to_string(value.bitWidth));
        append((info.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED) ? "'sb" : "'b");
        for (uint64_t bit = value.bitWidth; bit != 0;) {
          --bit;
          const bool v = (value.payload[bit / 8] >> (bit % 8)) & 1;
          const bool u = (value.payload[bytes + bit / 8] >> (bit % 8)) & 1;
          text += u ? (v ? 'z' : 'x') : (v ? '1' : '0');
        }
        continue;
      }
      if (item.type != vpiOperation)
        return invalid();
      VPIFixedPropertyValue property{};
      if (talos_rt_cached_vpi_fixed_property(context, item.cursor, vpiOpType,
                                             &property) != TALOS_RT_OK)
        return invalid();
      const auto *operation = findVPISourceOperator(property.payload);
      VPIRelationRange operands{};
      if (!operation ||
          talos_rt_cached_vpi_relation_range(context, item.cursor, vpiOperand,
                                             true, &operands) != TALOS_RT_OK ||
          operands.count != operation->arity)
        return invalid();
      const bool parentheses =
          operation->value == vpiMinTypMaxOp ||
          operation->precedence < item.parentPrecedence ||
          (operation->precedence == item.parentPrecedence &&
           item.parenthesizeEqual);
      if (parentheses) {
        append("(");
        pending.push_back(token(")"));
      }
      for (unsigned ordinal = operation->arity; ordinal != 0;) {
        --ordinal;
        Pending child;
        bool statement = false;
        if (talos_rt_cached_vpi_relation_target(
                context, operands.first + ordinal, &child.cursor, &child.type,
                &statement) != TALOS_RT_OK ||
            statement)
          return invalid();
        child.parentPrecedence = operation->precedence;
        child.parenthesizeEqual =
            operation->arity == 3
                ? ordinal != 2 || operation->value == vpiMinTypMaxOp
                : operation->arity == 2 &&
                      (ordinal == 0 ? operation->rightAssociative
                                    : !operation->rightAssociative);
        pending.push_back(std::move(child));
        if (ordinal != 0) {
          std::string separator =
              operation->arity == 3
                  ? std::string(1, operation->token[ordinal - 1])
                  : operation->token;
          pending.push_back(token(" " + separator + " "));
        }
      }
      if (operation->arity == 1)
        append(std::string(operation->token) + " ");
    }
    if (escapedIdentifier)
      text += ' ';
    result = std::move(text);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not decompile original VPI expression",
             vpiSystem);
    return false;
  }
}

// Render retained syntax without evaluating live leaves or inferring a name
// from a display hierarchy. A missing exact identifier is an unavailable query.
struct TemporalSpelling {
  uint32_t code;
  const char *token;
  uint32_t precedence;
  bool rightAssociative = false;
};

// IEEE 1800-2023 Table 16-3. Value expressions use a separate precedence
// domain and always bind tighter than sequence and property operators.
const TemporalSpelling *temporalSpelling(uint32_t code) {
  static constexpr TemporalSpelling spellings[] = {
      {vpiAcceptOnOp, "accept_on", 1},
      {vpiRejectOnOp, "reject_on", 1},
      {vpiSyncAcceptOnOp, "sync_accept_on", 1},
      {vpiSyncRejectOnOp, "sync_reject_on", 1},
      {vpiAlwaysOp, "always", 1},
      {vpiEventuallyOp, "eventually", 1},
      {vpiIfOp, "if", 1},
      {vpiIfElseOp, "if", 1},
      {vpiOverlapImplyOp, "|->", 2, true},
      {vpiNonOverlapImplyOp, "|=>", 2, true},
      {vpiOverlapFollowedByOp, "#-#", 2, true},
      {vpiNonOverlapFollowedByOp, "#=#", 2, true},
      {vpiUntilOp, "until", 3, true},
      {vpiUntilWithOp, "until_with", 3, true},
      {vpiImpliesOp, "implies", 3, true},
      {vpiIffOp, "iff", 4, true},
      {vpiCompOrOp, "or", 5},
      {vpiCompAndOp, "and", 6},
      {vpiNotOp, "not", 7},
      {vpiNexttimeOp, "nexttime", 7},
      {vpiIntersectOp, "intersect", 8},
      {vpiWithinOp, "within", 9},
      {vpiThroughoutOp, "throughout", 10, true},
      {vpiUnaryCycleDelayOp, "##", 11},
      {vpiCycleDelayOp, "##", 11},
      {vpiRepeatOp, "[=", 12},
      {vpiConsecutiveRepeatOp, "[*", 12},
      {vpiGotoRepeatOp, "[->", 12},
      {vpiFirstMatchOp, "first_match", 13}};
  for (const auto &spelling : spellings)
    if (spelling.code == code)
      return &spelling;
  return nullptr;
}

// The vpiName of a design object: its design name past the last hierarchy
// or package scope separator.
static void stripHierarchicalPrefix(std::string &name) {
  size_t separator = name.rfind('.');
  size_t namespaceSeparator = name.rfind("::");
  if (namespaceSeparator != std::string::npos &&
      (separator == std::string::npos || namespaceSeparator > separator))
    name.erase(0, namespaceSeparator + 2);
  else if (separator != std::string::npos)
    name.erase(0, separator + 1);
}

static bool instantiationSpelling(__vpiHandle *declaration,
                                  std::string &spelling) {
  auto *state = declaration->owner;
  __vpiHandle scope;
  scope.owner = state;
  if (talos_rt_cached_vpi_sequence_scope(state->context, declaration->cursor,
                                         scope.cursor, scope.exactVpiType) !=
      TALOS_RT_OK) {
    setError(state, "retained sequence declaration has no exact scope",
             vpiInternal);
    return false;
  }
  std::string prefix, fullName;
  if (!nameFor(&scope, prefix) || !nameFor(declaration, fullName))
    return false;
  // A package (including a compilation unit) is serialized as its name
  // followed by "::". Other scopes use a dot in the declaration's full name.
  // Remove the exact owner's prefix to obtain the local spelling, preserving
  // every character of an escaped identifier.
  bool qualify = scope.exactVpiType == vpiPackage;
  if (!qualify)
    prefix += '.';
  if (fullName.size() <= prefix.size() ||
      fullName.compare(0, prefix.size(), prefix) != 0) {
    setError(state, "retained sequence name disagrees with its scope",
             vpiInternal);
    return false;
  }
  if (qualify)
    spelling = prefix;
  spelling.append(fullName, prefix.size(), std::string::npos);
  return true;
}

bool decompileRetainedExpression(__vpiHandle *handle, std::string &result) {
  struct Pending {
    talos_rt_design_cursor_v1 cursor{};
    uint32_t kind = 0;
    std::string_view identifier;
    std::string token;
    // A token that is a declaration's name rather than fixed syntax.
    bool nameToken = false;
    // A temporal delay, repetition or range bound.
    bool bound = false;
    uint32_t parentPrecedence = 0;
    bool parenthesizeEqual = false;
    bool temporalParent = false;
    bool clockHandoff = false;
  };
  auto *context = handle->owner->context;
  TALOS_RT_TRY {
    std::string text;
    bool escaped = false;
    auto append = [&](std::string_view value) {
      if (escaped && !value.empty()) {
        if (value.front() != ' ')
          text += ' ';
        escaped = false;
      }
      text += value;
    };
    auto appendIdentifier = [&](std::string_view identifier) {
      bool escape = needsEscapedSpelling(identifier);
      if (escape)
        append("\\");
      append(identifier);
      escaped = escape;
    };
    auto token = [](std::string value) {
      Pending item;
      item.token = std::move(value);
      return item;
    };
    std::vector<Pending> pending{{handle->matchOccurrence.offset
                                      ? handle->matchOccurrence
                                      : handle->cursor,
                                  uint32_t(vpiTypeForHandle(handle)),
                                  {},
                                  {}}};
    while (!pending.empty()) {
      Pending item = std::move(pending.back());
      pending.pop_back();
      if (!item.kind) {
        if (item.nameToken)
          appendIdentifier(item.token);
        else
          append(item.token);
        continue;
      }
      VPIExpressionInfo expression{};
      if (talos_rt_cached_vpi_expression(context, item.cursor, &expression) !=
          TALOS_RT_OK) {
        if (item.identifier.empty()) {
          setError(handle->owner,
                   "exact source reference spelling is unavailable", vpiNotice);
          return false;
        }
        appendIdentifier(item.identifier);
        continue;
      }
      bool matchProjection = expression.sourceFlags ==
                             talos::reflection::expressionMatchProjection;
      if (item.kind == vpiConstant && !matchProjection) {
        if (talos::reflection::isVPIUnbasedLiteralCode(expression.code)) {
          char spelling[] = {'\'', "01xz"[expression.code & 3]};
          append(std::string_view(spelling, sizeof(spelling)));
          continue;
        }
        std::string decimal;
        if (item.bound &&
            decimalConstantSpelling(context, item.cursor, false, decimal)) {
          append(decimal);
          continue;
        }
        __vpiHandle literal;
        literal.owner = handle->owner;
        literal.cursor = item.cursor;
        literal.exactVpiType = vpiConstant;
        std::string spelling;
        if (!decompileSourceExpression(&literal, spelling))
          return false;
        append(spelling);
        continue;
      }
      if (talos::reflection::isVPILexicalFunctionCall(item.kind)) {
        const uint8_t *spelling = nullptr;
        uint64_t size = 0;
        if (talos_rt_cached_vpi_expression_operand_identifier(
                context, item.cursor, 0, &spelling, &size) != TALOS_RT_OK)
          return false;
        append(
            std::string_view(reinterpret_cast<const char *>(spelling), size));
        continue;
      }
      std::vector<Pending> children;
      for (uint32_t index = 0; index != expression.operandCount; ++index) {
        Pending child;
        if (talos_rt_cached_vpi_expression_operand(context, item.cursor, index,
                                                   &child.cursor,
                                                   &child.kind) != TALOS_RT_OK)
          return false;
        const uint8_t *name = nullptr;
        uint64_t size = 0;
        auto status = talos_rt_cached_vpi_expression_operand_identifier(
            context, item.cursor, index, &name, &size);
        if (status == TALOS_RT_OK)
          child.identifier =
              std::string_view(reinterpret_cast<const char *>(name), size);
        else if (status != TALOS_RT_EOF)
          return false;
        children.push_back(std::move(child));
      }
      std::vector<Pending> ordered;
      bool temporal =
          expression.sourceOnly &&
          (expression.sourceFlags & talos::reflection::expressionTemporal);
      auto *syntax = temporal ? temporalSpelling(expression.code) : nullptr;
      if (temporal && !syntax)
        return false;
      const auto *operation =
          !temporal && item.kind == vpiOperation
              ? talos::reflection::findVPISourceOnlyOperator(expression.code)
              : nullptr;
      bool strong =
          expression.sourceFlags & talos::reflection::expressionStrong;
      bool sequenceStrength =
          (expression.sourceFlags &
           talos::reflection::expressionStrengthKnown) &&
          talos::reflection::vpiTemporalSequenceOperator(expression.code);
      uint32_t precedence = syntax      ? syntax->precedence
                            : operation ? operation->precedence
                                        : 0;
      bool parenthesize =
          (syntax || operation) && temporal == item.temporalParent &&
          !sequenceStrength &&
          (precedence < item.parentPrecedence ||
           (precedence == item.parentPrecedence && item.parenthesizeEqual));
      if (operation && operation->value == vpiMinTypMaxOp)
        parenthesize = true;
      if (parenthesize)
        ordered.push_back(token("("));
      if (syntax) {
        uint32_t code = expression.code;
        if (sequenceStrength)
          ordered.push_back(token(strong ? "strong(" : "weak("));
        auto child = [&](unsigned index, bool equal = false) {
          children[index].parentPrecedence = precedence;
          children[index].parenthesizeEqual = equal;
          children[index].temporalParent = true;
          ordered.push_back(std::move(children[index]));
        };
        auto range = [&](unsigned first) {
          children[first].bound = true;
          ordered.push_back(std::move(children[first]));
          if (first + 1 != children.size()) {
            ordered.push_back(token(std::string(decompileColon)));
            children[first + 1].bound = true;
            ordered.push_back(std::move(children[first + 1]));
          }
        };
        std::string keyword = syntax->token;
        if (strong && talos::reflection::vpiTemporalOperatorHasStrength(code))
          keyword = "s_" + keyword;
        switch (code) {
        case vpiAlwaysOp:
        case vpiEventuallyOp:
        case vpiNexttimeOp:
          ordered.push_back(token(std::move(keyword)));
          if (children.size() > 1) {
            ordered.push_back(token("["));
            range(1);
            ordered.push_back(token("]"));
          }
          ordered.push_back(token(" "));
          child(0);
          break;
        case vpiNotOp:
          ordered.push_back(token("not "));
          child(0);
          break;
        case vpiFirstMatchOp:
          ordered.push_back(token("first_match("));
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(")"));
          break;
        case vpiIfOp:
        case vpiIfElseOp:
        case vpiAcceptOnOp:
        case vpiRejectOnOp:
        case vpiSyncAcceptOnOp:
        case vpiSyncRejectOnOp:
          ordered.push_back(token(std::move(keyword) + " ("));
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(") "));
          child(1, code == vpiIfElseOp);
          if (code == vpiIfElseOp) {
            ordered.push_back(token(" else "));
            child(2);
          }
          break;
        case vpiCycleDelayOp:
        case vpiUnaryCycleDelayOp: {
          unsigned first = code == vpiCycleDelayOp ? 2 : 1;
          if (code == vpiCycleDelayOp) {
            child(0);
            ordered.push_back(token(" "));
          }
          bool ranged = children.size() > first + 1;
          ordered.push_back(token(ranged ? "##[" : "##"));
          range(first);
          ordered.push_back(token(ranged ? "] " : " "));
          child(first - 1, code == vpiCycleDelayOp);
          break;
        }
        case vpiRepeatOp:
        case vpiConsecutiveRepeatOp:
        case vpiGotoRepeatOp:
          child(0);
          ordered.push_back(token(std::move(keyword)));
          range(1);
          ordered.push_back(token("]"));
          break;
        default:
          child(0, syntax->rightAssociative);
          ordered.push_back(token(" " + keyword + " "));
          child(1, !syntax->rightAssociative);
          break;
        }
        if (sequenceStrength)
          ordered.push_back(token(")"));
      } else if (matchProjection) {
        ordered.push_back(token("("));
        for (size_t index = 0; index != children.size(); ++index) {
          if (index)
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(")"));
      } else if (talos::reflection::isVPIMatchAssignment(item.kind)) {
        if (children.size() == 1) {
          bool prefix =
              expression.code == vpiPreIncOp || expression.code == vpiPreDecOp;
          std::string spelling =
              expression.code == vpiPreIncOp || expression.code == vpiPostIncOp
                  ? "++"
                  : "--";
          if (prefix)
            ordered.push_back(token(spelling));
          ordered.push_back(std::move(children[0]));
          if (!prefix)
            ordered.push_back(token(std::move(spelling)));
        } else {
          std::string spelling = " = ";
          if (expression.code != vpiAssignmentOp) {
            const auto *op =
                talos::reflection::findVPISourceOperator(expression.code);
            if (!op)
              return false;
            spelling = std::string(" ") + op->token + "= ";
          }
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(std::move(spelling)));
          ordered.push_back(std::move(children[1]));
        }
      } else if (item.kind == vpiCaseProperty) {
        ordered.push_back(token("case ("));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token(") "));
        for (size_t index = 1; index != children.size(); ++index)
          ordered.push_back(std::move(children[index]));
        ordered.push_back(token("endcase"));
      } else if (item.kind == vpiCasePropertyItem) {
        if (children.size() == 1)
          ordered.push_back(token("default"));
        for (size_t index = 1; index != children.size(); ++index) {
          if (index != 1)
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(std::string(decompileColon)));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token("; "));
      } else if (item.kind == vpiMulticlockSequenceExpr) {
        bool qualified =
            expression.sourceFlags & talos::reflection::expressionStrengthKnown;
        if (qualified || item.temporalParent)
          ordered.push_back(
              token(qualified ? (strong ? "strong(" : "weak(") : "("));
        for (size_t index = 0; index != children.size(); ++index) {
          children[index].clockHandoff = index != 0;
          ordered.push_back(std::move(children[index]));
        }
        if (qualified || item.temporalParent)
          ordered.push_back(token(")"));
      } else if (item.kind == vpiClockedSeq || item.kind == vpiClockedProp) {
        if (item.clockHandoff)
          ordered.push_back(
              token(expression.sourceFlags &
                            talos::reflection::clockedSequenceStrictHandoff
                        ? " ##1 "
                        : " ##0 "));
        if (item.temporalParent)
          ordered.push_back(token("("));
        ordered.push_back(token("@("));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token(") "));
        ordered.push_back(std::move(children[1]));
        if (item.temporalParent)
          ordered.push_back(token(")"));
      } else if (operation && expression.code == vpiCastOp) {
        // A cast's Typespec is already retained by its semantic root. Render
        // a proven equivalent integral type without inventing an alias name
        // from hierarchy (6.24.1, 37.59 details 3 and 5).
        auto typeInfo = [&](talos_rt_design_cursor_v1 cursor,
                            talos_rt_design_semantic_type_info_v1 &info) {
          talos_rt_design_cursor_v1 semantic{};
          return talos_rt_cached_design_semantic_root(
                     context, cursor, &semantic) == TALOS_RT_OK &&
                 talos_rt_cached_design_semantic_type_info(
                     context, semantic, &info) == TALOS_RT_OK &&
                 talos_rt_cached_design_semantic_bit_width(
                     context, semantic, &info.bit_width) == TALOS_RT_OK;
        };
        talos_rt_design_semantic_type_info_v1 target{}, operand{};
        if (children.size() != 1 || !typeInfo(item.cursor, target) ||
            !typeInfo(children[0].cursor, operand))
          return false;
        const bool sign = target.flags & TALOS_RT_DESIGN_SEMANTIC_SIGNED;
        const bool state = target.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE;
        const char *keyword = nullptr;
        uint32_t width = 0;
        bool keywordState = false;
        switch (target.kind) {
        case TALOS_RT_DESIGN_SEMANTIC_BIT:
          keyword = "bit";
          width = 1;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_LOGIC:
        case TALOS_RT_DESIGN_SEMANTIC_REG:
          keyword = "logic";
          width = 1;
          keywordState = true;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_BYTE:
          keyword = "byte";
          width = 8;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_SHORT_INT:
          keyword = "shortint";
          width = 16;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_INT:
          keyword = "int";
          width = 32;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_LONG_INT:
          keyword = "longint";
          width = 64;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_INTEGER:
          keyword = "integer";
          width = 32;
          keywordState = true;
          break;
        case TALOS_RT_DESIGN_SEMANTIC_TIME:
          keyword = "time";
          width = 64;
          keywordState = true;
          break;
        }
        std::string castType;
        if (keyword && target.bit_width == width && state == keywordState)
          castType = keyword;
        else {
          // Size casts preserve the operand's state domain. Restrict this
          // normalization to plain integral vectors: nominal aggregate/enum
          // types require their exact source type spelling.
          auto scalar = target;
          talos_rt_design_cursor_v1 scalarCursor{};
          if (talos_rt_cached_design_semantic_root(
                  context, item.cursor, &scalarCursor) != TALOS_RT_OK)
            return false;
          while (scalar.kind == TALOS_RT_DESIGN_SEMANTIC_PACKED_ARRAY &&
                 scalar.edge_count == 1) {
            talos_rt_design_semantic_type_edge_v1 edge{};
            if (talos_rt_cached_design_semantic_type_edge(
                    context, scalarCursor, 0, &edge) != TALOS_RT_OK ||
                edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_ELEMENT ||
                talos_rt_cached_design_semantic_type_info(
                    context, edge.child, &scalar) != TALOS_RT_OK)
              return false;
            scalarCursor = edge.child;
          }
          bool integral =
              (scalar.kind >= TALOS_RT_DESIGN_SEMANTIC_GENERIC_INTEGRAL &&
               scalar.kind <= TALOS_RT_DESIGN_SEMANTIC_INTEGER) ||
              scalar.kind == TALOS_RT_DESIGN_SEMANTIC_TIME;
          if (!integral || !target.bit_width ||
              state !=
                  bool(operand.flags & TALOS_RT_DESIGN_SEMANTIC_FOUR_STATE)) {
            setError(handle->owner, "exact cast target spelling is unavailable",
                     vpiNotice);
            return false;
          }
          castType = std::to_string(target.bit_width);
        }
        ordered.push_back(token(std::string(sign ? "signed'(" : "unsigned'(") +
                                castType + "'("));
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token("))"));
      } else if (operation) {
        if (operation->arity == 1)
          ordered.push_back(token(std::string(operation->token) + " "));
        for (size_t index = 0; index != children.size(); ++index) {
          if (index) {
            std::string separator =
                operation->arity == 3
                    ? std::string(1, operation->token[index - 1])
                    : operation->token;
            ordered.push_back(token(" " + separator + " "));
          }
          children[index].parentPrecedence = operation->precedence;
          children[index].parenthesizeEqual =
              operation->arity == 3
                  ? index != 2 || operation->value == vpiMinTypMaxOp
                  : operation->arity == 2 &&
                        (index == 0 ? operation->rightAssociative
                                    : !operation->rightAssociative);
          ordered.push_back(std::move(children[index]));
        }
      } else if (item.kind == vpiOperation && expression.code == vpiListOp) {
        for (auto &child : children) {
          if (&child != children.data())
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(child));
        }
      } else if (item.kind == vpiOperation) {
        bool repeated = expression.code == vpiMultiConcatOp;
        ordered.push_back(token("{ "));
        if (repeated) {
          ordered.push_back(std::move(children[0]));
          ordered.push_back(token(" { "));
        }
        for (size_t index = repeated ? 1 : 0; index != children.size();
             ++index) {
          if (index != size_t(repeated))
            ordered.push_back(token(std::string(decompileComma)));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(repeated ? " } }" : " }"));
      } else if (item.kind == vpiSequenceInst) {
        // IEEE 1800-2023 37.54: an instance retains its sequence declaration
        // and then its arguments in formal order, defaults included
        // (detail 1). It is spelled as the instantiation that names them.
        if (children.empty() || children[0].kind != vpiSequenceDecl) {
          setError(handle->owner,
                   "retained sequence instance has no declaration",
                   vpiInternal);
          return false;
        }
        __vpiHandle declaration;
        declaration.owner = handle->owner;
        declaration.cursor = children[0].cursor;
        declaration.exactVpiType = vpiSequenceDecl;
        std::string spelling;
        if (!instantiationSpelling(&declaration, spelling))
          return false;
        ordered.push_back(token(std::move(spelling)));
        if (children.size() > 1) {
          ordered.push_back(token("("));
          for (size_t index = 1; index != children.size(); ++index) {
            if (index != 1)
              ordered.push_back(token(std::string(decompileComma)));
            ordered.push_back(std::move(children[index]));
          }
          ordered.push_back(token(")"));
        }
      } else if (talos::reflection::isVPIBitSelection(item.kind) ||
                 item.kind == vpiVarSelect ||
                 item.kind == vpiPartSelect ||
                 item.kind == vpiIndexedPartSelect) {
        bool singleIndex = talos::reflection::isVPIBitSelection(item.kind) ||
                           item.kind == vpiVarSelect;
        if (item.kind == vpiVarSelect
                ? children.size() < 2
                : children.size() != (singleIndex ? 2u : 3u)) {
          setError(handle->owner, "retained selection has the wrong operands",
                   vpiInternal);
          return false;
        }
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token(" [ "));
        ordered.push_back(std::move(children[1]));
        if (!singleIndex) {
          ordered.push_back(
              token(item.kind == vpiPartSelect ? std::string(decompileColon)
                    : expression.code == 1     ? " +: "
                                               : " -: "));
          ordered.push_back(std::move(children[2]));
        }
        for (size_t index = 2; singleIndex && index != children.size();
             ++index) {
          ordered.push_back(token(" ] [ "));
          ordered.push_back(std::move(children[index]));
        }
        ordered.push_back(token(" ]"));
      } else if (talos::reflection::isVPIExpressionMember(item.kind,
                                                          expression.code)) {
        talos_rt_design_cursor_v1 aggregate{}, semantic{};
        talos_rt_design_semantic_type_edge_v1 edge{};
        uint32_t kind = 0;
        if (talos_rt_cached_vpi_expression_operand(
                context, item.cursor, 0, &aggregate, &kind) != TALOS_RT_OK ||
            talos_rt_cached_design_semantic_root(context, aggregate,
                                                 &semantic) != TALOS_RT_OK ||
            !semanticEdge(handle, semantic, expression.code - 1, edge) ||
            edge.name_size == 0) {
          setError(handle->owner, "retained member select has no member name",
                   vpiInternal);
          return false;
        }
        ordered.push_back(std::move(children[0]));
        ordered.push_back(token("."));
        ordered.push_back(token(std::string(
            reinterpret_cast<const char *>(edge.name), edge.name_size)));
        ordered.back().nameToken = true;
      } else {
        setError(handle->owner, "VPI expression has no decompiled spelling",
                 vpiNotice);
        return false;
      }
      if (parenthesize)
        ordered.push_back(token(")"));
      for (auto iterator = ordered.rbegin(); iterator != ordered.rend();
           ++iterator)
        pending.push_back(std::move(*iterator));
    }
    if (escaped)
      text += ' ';
    result = std::move(text);
    return true;
  }
  TALOS_RT_CATCH_ALL {
    setError(handle->owner, "could not decompile retained VPI expression",
             vpiSystem);
    return false;
  }
}

extern "C" TALOS_VPI_EXPORT PLI_BYTE8 *vpi_get_str(PLI_INT32 property,
                                                   vpiHandle opaque) {
  VPICallScope vpiCallScope;
  __vpiHandle *handle = findHandle(opaque);
  if (!handle)
    return nullptr;
  std::string &scratch = handle->owner->propertyStringScratch;
  if (property == vpiType) {
    PLI_INT32 type = vpiTypeForHandle(handle);
    const auto *descriptor =
        type == vpiUndefined
            ? nullptr
            : talos::reflection::findVPIObjectKind(static_cast<uint32_t>(type));
    if (!descriptor) {
      setError(handle->owner, "VPI object type has no symbolic spelling",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_TRY {
      scratch = descriptor->apiName;
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI type-name buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  if (handle->kind != VPIHandleKind::Object) {
    setError(handle->owner, "unsupported string property for VPI handle kind",
             vpiError);
    return nullptr;
  }
  if (handle->form == VPIObjectForm::SnapshotValue) {
    if (property == vpiName && handle->snapshot->variableView) {
      if (handle->snapshot->name.empty())
        return nullptr;
      TALOS_RT_TRY {
        scratch = handle->snapshot->name;
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not copy snapshot member name",
                 vpiSystem);
        return nullptr;
      }
    }
    if (property != vpiDecompile) {
      setError(handle->owner, "snapshot has no source declaration string",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_TRY {
      return decompileSnapshot(handle, *handle->snapshot, scratch)
                 ? scratch.data()
                 : nullptr;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not decompile VPI message value",
               vpiSystem);
      return nullptr;
    }
  }
  // Preserve the long-standing extension that gives synthetic port bits and
  // process records useful names even though those names are not properties
  // in the IEEE object diagrams.  Protected objects still reject the access.
  const bool extendedName = property == vpiName || property == vpiFullName;
  const auto *propertyDescriptor =
      extendedName ? nullptr : propertyFor(handle, property);
  if (extendedName) {
    if (handle->protectedObject) {
      setError(handle->owner,
               "property access is denied for a protected VPI object",
               vpiError);
      return nullptr;
    }
  } else if (!propertyDescriptor) {
    return nullptr;
  }
  if (propertyDescriptor &&
      propertyDescriptor->valueKind !=
          talos::reflection::VPIPropertyValueKind::String &&
      !propertyDescriptor->symbolicString) {
    setError(handle->owner, "property is not a string VPI property", vpiNotice);
    return nullptr;
  }
  if (propertyDescriptor &&
      propertyDescriptor->realization ==
          talos::reflection::VPIPropertyRealization::IndexedImage) {
    uint32_t value = 0;
    if (!indexedImagePropertyFor(handle, *propertyDescriptor, value))
      return nullptr;
    const auto *symbolic = talos::reflection::findVPIIntegerPropertyValue(
        propertyDescriptor->property, value);
    if (!symbolic || symbolic->symbolicName[0] == '\0') {
      setError(handle->owner,
               "VPI indexed integer property has no symbolic spelling",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_TRY {
      scratch = symbolic->symbolicName;
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI symbolic-property buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  // Exact optional declaration names apply to every named source kind.
  // Parameter decompilation separately uses the same declared identifier.
  const auto *imageDescriptor = propertyDescriptor;
  if (property == vpiName)
    imageDescriptor = talos::reflection::findVPIProperty(
        static_cast<uint32_t>(vpiTypeForHandle(handle)), property);
  const bool selectedName =
      property == vpiName && handle->form == VPIObjectForm::Indexed &&
      (handle->exactVpiType == vpiNetBit ||
       handle->exactVpiType == vpiRegBit) &&
      std::all_of(handle->selectionSteps.begin(), handle->selectionSteps.end(),
                  [](const VPISelectionStep &step) {
                    return !step.memberSelection && !step.associativeKey;
                  });
  __vpiHandle exactNameSource;
  if (selectedName) {
    exactNameSource.owner = handle->owner;
    exactNameSource.cursor = handle->cursor;
    exactNameSource.exactVpiType = handle->selectionRootType;
    inheritExpressionContext(exactNameSource, *handle);
  }
  VPIFixedPropertyValue optional{};
  const auto optionalStatus = optionalPropertyFor(
      selectedName ? &exactNameSource : handle, imageDescriptor, optional);
  if (optionalStatus == TALOS_RT_OK) {
    TALOS_RT_TRY {
      if (imageDescriptor->valueKind ==
          talos::reflection::VPIPropertyValueKind::String) {
        scratch.assign(reinterpret_cast<const char *>(optional.stringData),
                       static_cast<size_t>(optional.stringSize));
        if (selectedName)
          for (const auto &step : handle->selectionSteps)
            scratch += "[" + std::to_string(step.index) + "]";
        return scratch.data();
      }
      const auto *symbolic = talos::reflection::findVPIIntegerPropertyValue(
          imageDescriptor->property, static_cast<uint32_t>(optional.payload));
      if (imageDescriptor->symbolicString && symbolic &&
          symbolic->symbolicName[0]) {
        scratch = symbolic->symbolicName;
        return scratch.data();
      }
      setError(handle->owner, "VPI property has no symbolic string spelling",
               vpiNotice);
      return nullptr;
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI property string buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  if (optionalStatus != TALOS_RT_EOF)
    return nullptr;
  VPIFixedPropertyValue declarationName{};
  const bool hasDeclarationName =
      property == vpiDecompile && handle->form == VPIObjectForm::Design &&
      vpiTypeForHandle(handle) == vpiParameter &&
      talos_rt_cached_vpi_fixed_property(handle->owner->context, handle->cursor,
                                         vpiName,
                                         &declarationName) == TALOS_RT_OK;
  if (propertyDescriptor &&
      (propertyDescriptor->realization ==
           talos::reflection::VPIPropertyRealization::FixedImage ||
       propertyDescriptor->realization ==
           talos::reflection::VPIPropertyRealization::DefinitionImage)) {
    if (propertyDescriptor->symbolicString &&
        propertyDescriptor->valueKind ==
            talos::reflection::VPIPropertyValueKind::Integer) {
      VPIFixedPropertyValue value{};
      if (!fixedPropertyFor(handle, *propertyDescriptor, value) ||
          value.kind != static_cast<uint8_t>(propertyDescriptor->valueKind))
        return nullptr;
      const auto *symbolic = talos::reflection::findVPIIntegerPropertyValue(
          propertyDescriptor->property, static_cast<uint32_t>(value.payload));
      if (!symbolic || symbolic->symbolicName[0] == '\0') {
        setError(handle->owner,
                 "VPI integer property value has no symbolic spelling",
                 vpiNotice);
        return nullptr;
      }
      TALOS_RT_TRY {
        scratch = symbolic->symbolicName;
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "VPI symbolic-property buffer is out of memory",
                 vpiSystem);
        return nullptr;
      }
    }
    if (propertyDescriptor->valueKind !=
        talos::reflection::VPIPropertyValueKind::String) {
      setError(handle->owner, "property is not a string VPI property",
               vpiNotice);
      return nullptr;
    }
    VPIFixedPropertyValue value{};
    if (!fixedPropertyFor(handle, *propertyDescriptor, value) ||
        value.kind != static_cast<uint8_t>(propertyDescriptor->valueKind))
      return nullptr;
    if (property == vpiDefFile && value.stringSize == 0)
      return nullptr;
    TALOS_RT_TRY {
      scratch.assign(reinterpret_cast<const char *>(value.stringData),
                     static_cast<size_t>(value.stringSize));
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "VPI property string buffer is out of memory",
               vpiSystem);
      return nullptr;
    }
  }
  if (property == vpiDecompile) {
    if (handle->matchOccurrence.offset)
      return decompileRetainedExpression(handle, scratch) ? scratch.data()
                                                          : nullptr;
    VPIExpressionInfo expression{};
    if (handle->form == VPIObjectForm::Design && !handle->statement &&
        talos_rt_cached_vpi_expression(handle->owner->context, handle->cursor,
                                       &expression) == TALOS_RT_OK)
      return decompileRetainedExpression(handle, scratch) ? scratch.data()
                                                          : nullptr;
    if (hasDeclarationName)
      return decompileSourceExpression(handle, scratch) ? scratch.data()
                                                        : nullptr;
    const auto type = vpiTypeForHandle(handle);
    if (handle->form == VPIObjectForm::Design &&
        (type == vpiConstant || type == vpiOperation)) {
      talos_rt_design_info_v1 info{};
      if (!infoFor(handle, info))
        return nullptr;
      if (info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
        return decompileSourceExpression(handle, scratch) ? scratch.data()
                                                          : nullptr;
    }
    if (!nameFor(handle, scratch) || scratch.empty())
      return nullptr;
    talos_rt_design_cursor_v1 parent{};
    const uint8_t *parentName = nullptr;
    uint64_t parentNameSize = 0;
    if (talos_rt_cached_design_parent(handle->owner->context, handle->cursor,
                                      &parent) == TALOS_RT_OK &&
        talos_rt_cached_design_name(handle->owner->context, parent, &parentName,
                                    &parentNameSize) == TALOS_RT_OK &&
        parentNameSize != 0 && scratch.size() > parentNameSize &&
        std::memcmp(scratch.data(), parentName,
                    static_cast<size_t>(parentNameSize)) == 0) {
      size_t separator = static_cast<size_t>(parentNameSize);
      if (scratch[separator] == '.')
        scratch.erase(0, separator + 1);
      else if (scratch.size() > separator + 1 && scratch[separator] == ':' &&
               scratch[separator + 1] == ':')
        scratch.erase(0, separator + 2);
    }
    return scratch.data();
  }
  uint32_t objectType = static_cast<uint32_t>(vpiTypeForHandle(handle));
  const bool concreteTypespec = talos::reflection::vpiObjectSetContains(
      talos::reflection::VPIObjectSetID::ConcreteTypespecObjects, objectType);
  if (handle->form == VPIObjectForm::Indexed && objectType == vpiPortBit &&
      property == vpiName)
    return nullptr;
  if (property == vpiFullName &&
      (objectType == vpiIODecl || isSemanticObjectForm(handle->form) ||
       concreteTypespec)) {
    propertyFor(handle, property);
    return nullptr;
  }
  if (property == vpiFullName && handle->form == VPIObjectForm::Design &&
      (objectType == vpiParameter || objectType == vpiTypeParameter)) {
    talos_rt_design_cursor_v1 scope{};
    if (talos_rt_cached_vpi_definition_member_scope(
            handle->owner->context, handle->cursor, &scope) == TALOS_RT_OK) {
      const uint8_t *local = nullptr, *parent = nullptr;
      uint64_t localSize = 0, parentSize = 0;
      if (talos_rt_cached_design_name(handle->owner->context, handle->cursor,
                                      &local, &localSize) != TALOS_RT_OK ||
          talos_rt_cached_design_name(handle->owner->context, scope, &parent,
                                      &parentSize) != TALOS_RT_OK)
        return nullptr;
      TALOS_RT_TRY {
        scratch.assign(reinterpret_cast<const char *>(parent), parentSize);
        scratch.push_back('.');
        scratch.append(reinterpret_cast<const char *>(local), localSize);
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize parameter full name",
                 vpiSystem);
        return nullptr;
      }
    }
  }
  if (property == vpiFullName && objectType == vpiRefObj &&
      handle->form == VPIObjectForm::Design) {
    const uint8_t *memberName = nullptr;
    uint64_t memberNameSize = 0;
    VPIRelationRange range{};
    talos_rt_design_cursor_v1 instance{};
    uint32_t instanceType = 0;
    bool statement = false;
    if (talos_rt_cached_design_name(handle->owner->context, handle->cursor,
                                    &memberName,
                                    &memberNameSize) != TALOS_RT_OK ||
        memberNameSize == 0 ||
        talos_rt_cached_vpi_relation_range(handle->owner->context,
                                           handle->cursor, vpiInstance, false,
                                           &range) != TALOS_RT_OK ||
        talos_rt_cached_vpi_relation_target(handle->owner->context, range.first,
                                            &instance, &instanceType,
                                            &statement) != TALOS_RT_OK ||
        statement)
      return nullptr;
    const uint8_t *instanceName = nullptr;
    uint64_t instanceNameSize = 0;
    if (talos_rt_cached_design_name(handle->owner->context, instance,
                                    &instanceName,
                                    &instanceNameSize) != TALOS_RT_OK ||
        instanceNameSize == 0)
      return nullptr;
    TALOS_RT_TRY {
      scratch.assign(reinterpret_cast<const char *>(instanceName),
                     static_cast<size_t>(instanceNameSize));
      scratch.push_back('.');
      scratch.append(reinterpret_cast<const char *>(memberName),
                     static_cast<size_t>(memberNameSize));
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not materialize RefObj full name",
               vpiSystem);
      return nullptr;
    }
  }
  if (isSemanticObjectForm(handle->form) && property == vpiName) {
    if (handle->form == VPIObjectForm::TypespecMember) {
      talos_rt_design_semantic_type_edge_v1 edge{};
      if (!semanticEdge(handle, handle->semanticCursor, handle->semanticEdge,
                        edge) ||
          edge.role != TALOS_RT_DESIGN_SEMANTIC_EDGE_MEMBER ||
          edge.name_size == 0)
        return nullptr;
      TALOS_RT_TRY {
        scratch.assign(reinterpret_cast<const char *>(edge.name),
                       static_cast<size_t>(edge.name_size));
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize member name", vpiSystem);
        return nullptr;
      }
    }
    if (handle->form != VPIObjectForm::Typespec)
      return nullptr;
    talos_rt_design_semantic_type_info_v1 info{};
    if (!semanticTypeInfo(handle, handle->semanticCursor, info) ||
        (info.kind != TALOS_RT_DESIGN_SEMANTIC_CLASS &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_PROCESS &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_MAILBOX &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE &&
         info.kind != TALOS_RT_DESIGN_SEMANTIC_VIRTUAL_INTERFACE))
      return nullptr;
    TALOS_RT_TRY {
      if (info.name_size != 0) {
        scratch.assign(reinterpret_cast<const char *>(info.name),
                       static_cast<size_t>(info.name_size));
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_PROCESS) {
        scratch = "process";
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_SEMAPHORE) {
        scratch = "semaphore";
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_MAILBOX) {
        scratch = "mailbox$" + std::to_string(handle->semanticCursor.offset);
      } else if (info.kind == TALOS_RT_DESIGN_SEMANTIC_CLASS &&
                 info.identity_target.offset != 0) {
        const uint8_t *name = nullptr;
        uint64_t size = 0;
        if (talos_rt_cached_design_name(handle->owner->context,
                                        info.identity_target, &name,
                                        &size) != TALOS_RT_OK ||
            size == 0)
          return nullptr;
        scratch.assign(reinterpret_cast<const char *>(name),
                       static_cast<size_t>(size));
        size_t dot = scratch.rfind('.');
        size_t colon = scratch.rfind("::");
        if (colon != std::string::npos &&
            (dot == std::string::npos || colon > dot))
          scratch.erase(0, colon + 2);
        else if (dot != std::string::npos)
          scratch.erase(0, dot + 1);
      } else {
        return nullptr;
      }
      return scratch.data();
    }
    TALOS_RT_CATCH_ALL {
      setError(handle->owner, "could not materialize typespec name", vpiSystem);
      return nullptr;
    }
  }
  if (property == vpiName || property == vpiFullName) {
    if (handle->form == VPIObjectForm::Design &&
        (objectType == vpiBitSelect || objectType == vpiVarSelect)) {
      // A bit select has one index; a variable select of a multidimensional
      // array has one for each dimension (37.19, 37.58).
      std::string selection;
      auto append = [&](vpiHandle indexHandle) {
        int64_t index = 0;
        bool known = readKnownExpressionInteger(findHandle(indexHandle), index);
        vpi_release_handle(indexHandle);
        if (!known) {
          setError(handle->owner, "selected object has no known index",
                   vpiNotice);
          return false;
        }
        TALOS_RT_TRY {
          selection += "[" + std::to_string(index) + "]";
          return true;
        }
        TALOS_RT_CATCH_ALL {
          setError(handle->owner, "could not materialize selection name",
                   vpiSystem);
          return false;
        }
      };
      if (objectType == vpiBitSelect) {
        vpiHandle indexHandle = vpi_handle(vpiIndex, opaque);
        if (!indexHandle || !append(indexHandle))
          return nullptr;
      } else {
        vpiHandle iterator = vpi_iterate(vpiIndex, opaque);
        if (!iterator)
          return nullptr;
        while (vpiHandle indexHandle = vpi_scan(iterator))
          if (!append(indexHandle)) {
            vpi_release_handle(iterator);
            return nullptr;
          }
      }
      vpiHandle parent = vpi_handle(vpiParent, opaque);
      if (!parent)
        return nullptr;
      // Build the name in its own string: the parent's name may live in this
      // context's string buffer, which the result then replaces.
      const char *base = vpi_get_str(property, parent);
      std::string name;
      bool built = false;
      TALOS_RT_TRY {
        if (base) {
          name = base;
          name += selection;
          built = true;
        }
      }
      TALOS_RT_CATCH_ALL {}
      vpi_release_handle(parent);
      if (!base)
        return nullptr;
      if (!built) {
        setError(handle->owner, "could not materialize selection name",
                 vpiSystem);
        return nullptr;
      }
      scratch = std::move(name);
      return scratch.data();
    }
    if ((objectType == vpiNetBit || objectType == vpiRegBit) &&
        isSourceSelection(handle)) {
      const auto *policy = valuePolicyFor(handle);
      VPIValueSource source{};
      VPISelectedSpan span{};
      if (!policy || !valueSourceFor(handle, *policy, source) ||
          selectedObjectSpan(handle, source, 1, false, span) != TALOS_RT_OK) {
        setError(handle->owner, "selected bit has no current existing name",
                 vpiNotice);
        return nullptr;
      }
      __vpiHandle parent;
      parent.owner = handle->owner;
      parent.cursor = span.cursor;
      parent.exactVpiType = span.exactType;
      inheritExpressionContext(parent, *handle);
      talos_rt_design_cursor_v1 semanticCursor{};
      talos_rt_design_semantic_type_info_v1 semantic{};
      if (!semanticCursorFor(&parent, semanticCursor) ||
          talos_rt_cached_design_semantic_type_info(handle->owner->context,
                                                    semanticCursor,
                                                    &semantic) != TALOS_RT_OK ||
          !nameFor(&parent, scratch))
        return nullptr;
      bool hasRange =
          (semantic.flags & TALOS_RT_DESIGN_SEMANTIC_HAS_RANGE) != 0;
      bool ascending = hasRange && semantic.range_left < semantic.range_right;
      __int128 index = hasRange ? semantic.range_right : 0;
      index += ascending ? -static_cast<__int128>(span.offset) : span.offset;
      if (index < INT64_MIN || index > INT64_MAX)
        return nullptr;
      if (property == vpiName) {
        VPIFixedPropertyValue exact{};
        auto nameStatus = talos_rt_cached_vpi_fixed_property(
            handle->owner->context, parent.cursor, vpiName, &exact);
        if (nameStatus == TALOS_RT_OK) {
          scratch.assign(reinterpret_cast<const char *>(exact.stringData),
                         static_cast<size_t>(exact.stringSize));
        } else if (nameStatus == TALOS_RT_EOF) {
          size_t dot = scratch.rfind('.'), colon = scratch.rfind("::");
          if (colon != std::string::npos &&
              (dot == std::string::npos || colon > dot))
            scratch.erase(0, colon + 2);
          else if (dot != std::string::npos)
            scratch.erase(0, dot + 1);
        } else
          return nullptr;
      }
      scratch += "[" + std::to_string(static_cast<int64_t>(index)) + "]";
      return scratch.data();
    }
    if (property == vpiName && objectType == vpiModport) {
      VPIModportBinding binding{};
      if (talos_rt_cached_vpi_modport_binding(
              handle->owner->context, handle->cursor, &binding) != TALOS_RT_OK)
        return nullptr;
      TALOS_RT_TRY {
        scratch.assign(reinterpret_cast<const char *>(binding.name),
                       static_cast<size_t>(binding.nameSize));
        return scratch.data();
      }
      TALOS_RT_CATCH_ALL {
        setError(handle->owner, "could not materialize modport name",
                 vpiSystem);
        return nullptr;
      }
    }
    if (property == vpiName) {
      VPIClassMemberBinding member{};
      if (talos_rt_cached_vpi_class_member(
              handle->owner->context, handle->cursor, &member) == TALOS_RT_OK) {
        return nameFor(handle, scratch, true) ? scratch.data() : nullptr;
      }
    }
    if (property == vpiFullName && handle->dynamicObject) {
      VPIClassMemberBinding member{};
      if (talos_rt_cached_vpi_class_member(
              handle->owner->context, handle->cursor, &member) == TALOS_RT_OK &&
          !member.isStatic && !member.isMethod)
        return nullptr;
    }
    bool localName =
        talos::reflection::hasVPILocalDeclarationDirection(objectType);
    if (!handle->statement &&
        (property == vpiName || isVariableVPIKind(objectType))) {
      talos_rt_design_info_v1 info{};
      if (!infoFor(handle, info))
        return nullptr;
      if (isAssertionLocal(info)) {
        if (property == vpiFullName)
          return nullptr;
        localName = true;
      }
      if (property == vpiName &&
          info.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT &&
          concreteTypespec && handle->exactVpiType != vpiClassTypespec &&
          (info.capabilities & TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC) == 0)
        return nullptr;
    }
    if (property == vpiName && objectType == vpiSysFuncCall &&
        handle->form == VPIObjectForm::Design && !handle->statement) {
      const uint8_t *spelling = nullptr;
      uint64_t size = 0;
      if (talos_rt_cached_vpi_expression_operand_identifier(
              handle->owner->context, handle->cursor, 0, &spelling, &size) ==
          TALOS_RT_OK) {
        auto name = talos::reflection::lexicalSystemFunction(
            std::string_view(reinterpret_cast<const char *>(spelling), size));
        TALOS_RT_TRY {
          scratch = name;
          return scratch.data();
        }
        TALOS_RT_CATCH_ALL {
          setError(handle->owner, "VPI name buffer is out of memory",
                   vpiSystem);
          return nullptr;
        }
      }
    }
    __vpiHandle callee;
    __vpiHandle *nameSource = handle;
    if (property == vpiName && objectType == vpiFuncCall &&
        handle->form == VPIObjectForm::Design &&
        talos_rt_cached_vpi_expression_operand(
            handle->owner->context, handle->cursor, 0, &callee.cursor,
            &callee.exactVpiType) == TALOS_RT_OK &&
        callee.exactVpiType == vpiFunction) {
      callee.owner = handle->owner;
      nameSource = &callee;
    }
    if (!nameFor(nameSource, scratch))
      return nullptr;
    if (scratch.empty())
      return nullptr;
    if (property == vpiFullName && handle->statement) {
      if (!fullNameForStatement(handle, scratch))
        return nullptr;
      return scratch.data();
    }
    if (property == vpiName && handle->statement) {
      if (scratch.size() > 2 && scratch.front() == '\\' &&
          scratch.back() == ' ') {
        scratch.pop_back();
        scratch.erase(0, 1);
      }
      return scratch.data();
    }
    if (property == vpiName && !localName) {
      if (handle->exactVpiType == vpiPackage && scratch.size() >= 2 &&
          scratch.compare(scratch.size() - 2, 2, "::") == 0)
        scratch.resize(scratch.size() - 2);
      stripHierarchicalPrefix(scratch);
    }
    return scratch.data();
  }
  if (property == vpiFile) {
    if (handle->originalTypeDefault) {
      VPITypeDefaultInfo original{};
      if (talos_rt_cached_vpi_type_default(handle->owner->context,
                                           handle->cursor,
                                           &original) != TALOS_RT_OK ||
          !original.fileSize)
        return nullptr;
      scratch.assign(reinterpret_cast<const char *>(original.file),
                     original.fileSize);
      return scratch.data();
    }
    const uint8_t *file = nullptr;
    uint64_t size = 0;
    uint32_t line = 0, column = 0;
    if (talos_rt_cached_design_source(handle->owner->context, handle->cursor,
                                      &file, &size, &line,
                                      &column) != TALOS_RT_OK)
      return nullptr;
    if (size == 0) {
      scratch.clear();
      return nullptr;
    }
    scratch.assign(reinterpret_cast<const char *>(file),
                   static_cast<size_t>(size));
    return scratch.data();
  }
  setError(handle->owner, "unsupported string VPI property", vpiNotice);
  return nullptr;
}
