//===- RandomSamplerPlan.h - Compiler-generated Boolean sampling plans ----===//

#pragma once

#include "talos/Runtime/Runtime.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <unordered_set>
#include <utility>
#include <vector>

namespace talos::random {

inline bool isRealInstruction(unsigned opcode) {
  return opcode >= TALOS_RT_RANDOM_REAL32_BITS_V1 &&
         opcode <= TALOS_RT_RANDOM_REAL_IS_FINITE_V1;
}

/// The host and both target program readers share the scalar/rank wire shape.
/// Typed operand provenance is additionally checked while compiling the plan.
inline bool validRealInstruction(unsigned opcode, unsigned width,
                                 unsigned flags, unsigned operand,
                                 uint64_t auxiliary, unsigned inputWidth) {
  if (!isRealInstruction(opcode) || operand || auxiliary || !inputWidth ||
      (flags && (opcode != TALOS_RT_RANDOM_REAL_CAST_V1 ||
                 flags != TALOS_RT_RANDOM_INSTRUCTION_SIGNED)))
    return false;
  switch (opcode) {
  case TALOS_RT_RANDOM_REAL32_BITS_V1:
    return width == 32 && inputWidth == 32;
  case TALOS_RT_RANDOM_REAL64_BITS_V1:
    return width == 64 && inputWidth == 64;
  case TALOS_RT_RANDOM_REAL32_FROM_RANK_V1:
    return width == 32 && inputWidth == TALOS_RT_REAL32_RANK_BITS;
  case TALOS_RT_RANDOM_REAL64_FROM_RANK_V1:
    return width == 64 && inputWidth == TALOS_RT_REAL64_RANK_BITS;
  case TALOS_RT_RANDOM_REAL_RANK_VALID_V1:
    return width == 1 && (inputWidth == TALOS_RT_REAL32_RANK_BITS ||
                          inputWidth == TALOS_RT_REAL64_RANK_BITS);
  case TALOS_RT_RANDOM_REAL_TO_BITS_V1:
    return (width == 32 || width == 64) && inputWidth == width;
  case TALOS_RT_RANDOM_REAL_CAST_V1:
    return width == 32 || width == 64;
  case TALOS_RT_RANDOM_REAL_TO_INTEGER_V1:
  case TALOS_RT_RANDOM_REAL_TRUNCATE_INTEGER_V1:
    return width && (inputWidth == 32 || inputWidth == 64);
  case TALOS_RT_RANDOM_REAL_IS_FINITE_V1:
    return width == 1 && (inputWidth == 32 || inputWidth == 64);
  }
  return false;
}

/// A complemented-edge AND graph. Handles 0 and 1 are false and true; the low
/// bit of every other handle negates its node. The compiler lowers constraint
/// arithmetic before writing this pointer-free, little-endian plan. IEEE cell
/// inputs bind deterministic numeric conversions of live state payloads.
enum class PlanOpcode : uint32_t {
  Constant = 0,
  RandomBit = 1,
  CaptureBit = 2,
  ConstraintEnabled = 3,
  And = 4,
  // a is the capture index and b is a signed-coordinate bit. The first/last
  // pair is the complete finite IEEE decoder cell, before property clipping.
  // Nonfinite captures have zero placeholders and retain their IEEE guards.
  Real32FirstBit = 5,
  Real32LastBit = 6,
  Real64FirstBit = 7,
  Real64LastBit = 8,
  // Binary64 state rounded to binary32, for promoted shortreal comparisons.
  Real32From64FirstBit = 9,
  Real32From64LastBit = 10,
  // a names an INSIDE_SEQUENCE instruction in the core program.
  InsideSequence = 11,
  // Bit b of the current row of the FOREACH_BEGIN instruction a.
  RowBit = 12,
  // The conjunction of the handle a over the rows of the FOREACH_BEGIN
  // instruction b. Nodes that depend on a row are read only through this, or as
  // the root of an END_SOFT_ROWS instruction. Inside another body it depends on
  // the row of that one.
  ForEach = 13,
};

inline unsigned realCellPrecision(PlanOpcode opcode) {
  switch (opcode) {
  case PlanOpcode::Real32FirstBit:
  case PlanOpcode::Real32LastBit:
  case PlanOpcode::Real32From64FirstBit:
  case PlanOpcode::Real32From64LastBit:
    return 32;
  case PlanOpcode::Real64FirstBit:
  case PlanOpcode::Real64LastBit:
    return 64;
  default:
    return 0;
  }
}

inline bool realCellNarrowed(PlanOpcode opcode) {
  return opcode == PlanOpcode::Real32From64FirstBit ||
         opcode == PlanOpcode::Real32From64LastBit;
}

struct PlanNode {
  PlanOpcode opcode;
  uint32_t a, b;
};

/// The entries that a vector of `size` has room for if it doubles its storage
/// whenever it is full. What decides how a constraint is solved must not depend
/// on the standard library or the pointer size of the platform.
inline uint64_t grownSize(uint64_t size) {
  uint64_t capacity = 1;
  while (capacity < size)
    capacity *= 2;
  return size ? capacity : 0;
}

/// The most bytes that several tables take together while some of them double.
/// They grow one after the other, so only one exists twice at a time.
class GrowingBytes {
public:
  void add(uint64_t bytes, bool grows) {
    total += grows ? 2 * bytes : bytes;
    if (grows)
      old = std::max(old, bytes);
  }
  uint64_t most() const { return total + old; }

private:
  uint64_t total = 0, old = 0;
};

/// Mixes an integral key for FlatMap's power-of-two tables.
struct IntegerHash {
  size_t operator()(uint64_t value) const {
    value ^= value >> 33;
    value *= 0xff51afd7ed558ccdull;
    value ^= value >> 33;
    return static_cast<size_t>(value);
  }
};

/// Open-addressing hash table for the integral keys of circuits and decision
/// diagrams. A node-based std::unordered_map allocates once per entry, which
/// dominated sampling relations made of many small components. A returned
/// pointer stays valid until the next insertion.
template <typename Key, typename Value, typename Hash = IntegerHash>
class FlatMap {
public:
  Value *find(const Key &key) {
    return const_cast<Value *>(std::as_const(*this).find(key));
  }
  const Value *find(const Key &key) const {
    if (slots.empty())
      return nullptr;
    for (size_t index = Hash{}(key) & (slots.size() - 1);;
         index = (index + 1) & (slots.size() - 1)) {
      const Slot &slot = slots[index];
      if (!slot.used)
        return nullptr;
      if (slot.key == key)
        return &slot.value;
    }
  }
  bool contains(const Key &key) const { return find(key) != nullptr; }
  uint64_t slotCount() const { return slots.size(); }
  /// Whether inserting `entries` more may double the slots.
  bool growsBy(size_t entries) const {
    return (count + entries + 1) * 4 > slots.size() * 3;
  }
  void reserve(size_t entries) {
    while ((entries + 1) * 4 > slots.size() * 3)
      grow();
  }
  /// The caller establishes that `key` is present.
  const Value &at(const Key &key) const { return *find(key); }

  /// Insert `value` unless `key` is present. Returns the entry and whether
  /// it was inserted.
  std::pair<Value *, bool> insert(const Key &key, const Value &value) {
    if ((count + 1) * 4 > slots.size() * 3)
      grow();
    for (size_t index = Hash{}(key) & (slots.size() - 1);;
         index = (index + 1) & (slots.size() - 1)) {
      Slot &slot = slots[index];
      if (!slot.used) {
        slot = {key, value, true};
        ++count;
        return {&slot.value, true};
      }
      if (slot.key == key)
        return {&slot.value, false};
    }
  }

private:
  struct Slot {
    Key key{};
    Value value{};
    bool used = false;
  };

  void grow() {
    std::vector<Slot> old(slots.empty() ? 16 : slots.size() * 2);
    old.swap(slots);
    count = 0;
    for (const Slot &slot : old)
      if (slot.used)
        insert(slot.key, slot.value);
  }

  std::vector<Slot> slots;
  size_t count = 0;
};

class BooleanCircuit {
public:
  using ID = uint32_t;
  static constexpr uint32_t noVariable = UINT32_MAX;
  static constexpr ID missing = UINT32_MAX;

  BooleanCircuit() {
    nodes.push_back({PlanOpcode::Constant, 0, 0});
    firstVariables.push_back(noVariable);
    mandatoryLiterals.push_back(false);
  }

  void reserve(size_t gates) {
    nodes.reserve(nodes.size() + gates);
    firstVariables.reserve(firstVariables.size() + gates);
    mandatoryLiterals.reserve(mandatoryLiterals.size() + gates);
    unique.reserve(gates);
  }

  ID input(PlanOpcode opcode, uint32_t a, uint32_t b = 0) {
    ID id = static_cast<ID>(nodes.size() * 2);
    nodes.push_back({opcode, a, b});
    firstVariables.push_back(opcode == PlanOpcode::RandomBit ? b : noVariable);
    mandatoryLiterals.push_back(opcode == PlanOpcode::RandomBit);
    return id;
  }

  /// Remove all but the first `gates` gates, with their storage.
  void truncate(size_t gates) {
    nodes = std::vector<PlanNode>(nodes.begin(), nodes.begin() + gates);
    firstVariables = std::vector<uint32_t>(firstVariables.begin(),
                                           firstVariables.begin() + gates);
    mandatoryLiterals.resize(gates);
    unique = {};
    cofactors = {};
    restrictStamps = {};
    restrictValues = {};
    restrictGeneration = 0;
    for (size_t gate = 0; gate != gates; ++gate)
      if (nodes[gate].opcode == PlanOpcode::And)
        unique.insert((uint64_t(nodes[gate].a) << 32) | nodes[gate].b,
                      static_cast<ID>(gate * 2));
  }

  ID conjunction(ID a, ID b) {
    if (!a || !b || a == (b ^ 1))
      return 0;
    if (a == 1 || a == b)
      return b;
    if (b == 1)
      return a;
    // Absorption and a contradictory literal inside an AND are common after
    // substituting a live capture into a compiler-bit-blasted carry chain.
    auto absorb = [&](ID outer, ID inner, ID &result) {
      if ((inner & 1) || nodes[inner / 2].opcode != PlanOpcode::And)
        return false;
      const PlanNode &node = nodes[inner / 2];
      if (outer == node.a || outer == node.b) {
        result = inner;
        return true;
      }
      if (outer == (node.a ^ 1) || outer == (node.b ^ 1)) {
        result = 0;
        return true;
      }
      return false;
    };
    ID result;
    if (absorb(a, b, result) || absorb(b, a, result))
      return result;
    if (a > b)
      std::swap(a, b);
    uint64_t key = (uint64_t(a) << 32) | b;
    auto [found, inserted] =
        unique.insert(key, static_cast<ID>(nodes.size() * 2));
    if (!inserted)
      return *found;
    result = *found;
    nodes.push_back({PlanOpcode::And, a, b});
    firstVariables.push_back(std::min(firstVariable(a), firstVariable(b)));
    mandatoryLiterals.push_back(hasMandatoryLiteral(a) ||
                                hasMandatoryLiteral(b));
    return result;
  }

  ID disjunction(ID a, ID b) { return conjunction(a ^ 1, b ^ 1) ^ 1; }
  ID exclusiveOr(ID a, ID b) {
    return disjunction(conjunction(a, b ^ 1), conjunction(a ^ 1, b));
  }
  ID conditional(ID condition, ID yes, ID no) {
    if (yes == no)
      return yes;
    if (yes == 1)
      return disjunction(condition, no);
    if (no == 0)
      return conjunction(condition, yes);
    if (yes == 0)
      return conjunction(condition ^ 1, no);
    if (no == 1)
      return disjunction(condition ^ 1, yes);
    return disjunction(conjunction(condition, yes),
                       conjunction(condition ^ 1, no));
  }

  uint32_t firstVariable(ID id) const { return firstVariables[id / 2]; }
  /// Whether traversing positive ANDs reaches a mandatory random literal.
  /// Negating an AND stops that traversal; negating a random bit retains it.
  /// Each gate computes this flag once, so arithmetic without such literals
  /// can skip the propagation walk and its temporary graph inventory.
  bool hasMandatoryLiteral(ID id) const {
    return mandatoryLiterals[id / 2] &&
           (!(id & 1) || nodes[id / 2].opcode == PlanOpcode::RandomBit);
  }
  const std::vector<PlanNode> &getNodes() const { return nodes; }
  /// The most that the storage takes while `gates` more are created.
  uint64_t storageBytes(size_t gates = 0) const {
    // The gates and their first variables are two vectors.
    constexpr uint64_t gateBytes = 12, variableBytes = 4, uniqueBytes = 16,
                       cofactorBytes = 24;
    uint64_t capacity = grownSize(nodes.size());
    bool grows = nodes.size() + gates > capacity;
    GrowingBytes bytes;
    bytes.add(capacity * gateBytes, grows);
    bytes.add(capacity * variableBytes, grows);
    bytes.add(unique.slotCount() * uniqueBytes, unique.growsBy(gates));
    bytes.add(cofactors.slotCount() * cofactorBytes, cofactors.growsBy(gates));
    return bytes.most();
  }

  /// The cofactors of `id` by `variable`, read off the gates conditional()
  /// builds, when `id` decides `variable` and its branches do not read it.
  /// Exported decision diagrams have this form; a decision diagram's import
  /// then needs no cofactor walk.
  bool decision(ID id, uint32_t variable, ID &low, ID &high) const {
    auto literal = [&](ID input) {
      return input > 1 && nodes[input / 2].opcode == PlanOpcode::RandomBit &&
             nodes[input / 2].b == variable;
    };
    auto independent = [&](ID input) {
      return firstVariable(input) > variable;
    };
    // Finds the literal operand of a positive AND and its other operand.
    auto split = [&](ID gate, ID &other, bool &positive) {
      const PlanNode &node = nodes[gate / 2];
      if ((gate & 1) || node.opcode != PlanOpcode::And)
        return false;
      for (auto [input, rest] :
           {std::pair(node.a, node.b), std::pair(node.b, node.a)})
        if (literal(input) && independent(rest)) {
          other = rest;
          positive = !(input & 1);
          return true;
        }
      return false;
    };
    if (literal(id)) {
      high = (id & 1) ^ 1;
      low = high ^ 1;
      return true;
    }
    ID other;
    bool positive;
    if (split(id, other, positive)) {
      // x & y, or !x & n.
      high = positive ? other : 0;
      low = positive ? 0 : other;
      return true;
    }
    if (split(id ^ 1, other, positive)) {
      // !(x & q) = x ? !q : 1, or !(!x & q) = x ? 1 : !q.
      high = positive ? other ^ 1 : 1;
      low = positive ? 1 : other ^ 1;
      return true;
    }
    // !(!(x & y) & !(!x & n)) = x ? y : n.
    const PlanNode &node = nodes[id / 2];
    ID first, second;
    bool firstPositive, secondPositive;
    if (!(id & 1) || node.opcode != PlanOpcode::And ||
        !split(node.a ^ 1, first, firstPositive) ||
        !split(node.b ^ 1, second, secondPositive) ||
        firstPositive == secondPositive)
      return false;
    high = firstPositive ? first : second;
    low = firstPositive ? second : first;
    return true;
  }

  /// Restrict one variable. Hash-consing the simplified
  /// cofactors lets the sampler construct only the final relation's decision
  /// diagram, without constructing diagrams for intermediate arithmetic.
  /// Adds the number of gates it computed to `visited`.
  ID cofactor(ID root, uint32_t variable, bool high,
              size_t *visited = nullptr) {
    // Complemented handles share one memo: restricting !f negates the
    // restriction of f. Pending entries always name the positive node.
    auto known = [&](ID id, ID &result) {
      if (firstVariable(id) > variable ||
          (nodes[id / 2].opcode == PlanOpcode::RandomBit &&
           nodes[id / 2].b != variable)) {
        result = id;
        return true;
      }
      const auto *found =
          cofactors.find((uint64_t(id & ~ID(1)) << 32) | variable);
      if (!found)
        return false;
      result = high ? found->second : found->first;
      if (result == missing)
        return false;
      result ^= id & 1;
      return true;
    };
    std::vector<ID> pending{root & ~ID(1)};
    ID result = 0;
    while (!pending.empty()) {
      ID id = pending.back();
      if (known(id, result)) {
        pending.pop_back();
        continue;
      }
      PlanNode node = nodes[id / 2];
      if (node.opcode == PlanOpcode::RandomBit)
        result = ID(high);
      else {
        ID a = 0, b = 0;
        bool knownA = known(node.a, a), knownB = known(node.b, b);
        // A false child settles either polarity without visiting its sibling.
        if ((knownA && a == 0) || (knownB && b == 0))
          result = 0;
        else if (!knownA) {
          pending.push_back(node.a & ~ID(1));
          continue;
        } else if (!knownB) {
          pending.push_back(node.b & ~ID(1));
          continue;
        } else
          result = a == node.a && b == node.b ? id : conjunction(a, b);
      }
      auto *found = cofactors
                        .insert((uint64_t(id) << 32) | variable,
                                std::make_pair(missing, missing))
                        .first;
      (high ? found->second : found->first) = result;
      if (visited)
        ++*visited;
      pending.pop_back();
    }
    return result ^ (root & 1);
  }

  /// Substitute arbitrary accepted stage inputs. Only reachable nodes are
  /// visited; fixed bits remain constants and never multiply a model count.
  ID restrict(ID root, const std::vector<bool> &values,
              const std::vector<bool> &selected) {
    // Memoize in arrays stamped per call; the gates this call creates are
    // results only and are never looked up.
    size_t size = nodes.size();
    if (restrictStamps.size() < size) {
      restrictStamps.resize(size, 0);
      restrictValues.resize(size, 0);
    }
    if (++restrictGeneration == 0) {
      std::fill(restrictStamps.begin(), restrictStamps.end(), 0);
      restrictGeneration = 1;
    }
    auto settle = [&](ID id, ID value) {
      restrictStamps[id / 2] = restrictGeneration;
      restrictValues[id / 2] = value;
    };
    auto known = [&](ID id) {
      return id / 2 == 0 || restrictStamps[id / 2] == restrictGeneration;
    };
    auto value = [&](ID id) {
      return (id / 2 == 0 ? 0 : restrictValues[id / 2]) ^ (id & 1);
    };
    std::vector<ID> pending{root & ~ID(1)};
    while (!pending.empty()) {
      ID id = pending.back();
      if (known(id)) {
        pending.pop_back();
        continue;
      }
      PlanNode node = nodes[id / 2];
      if (node.opcode == PlanOpcode::RandomBit)
        settle(id, selected[node.b] ? ID(values[node.b]) : id);
      else {
        if (!known(node.a)) {
          pending.push_back(node.a & ~ID(1));
          continue;
        }
        if (!known(node.b)) {
          pending.push_back(node.b & ~ID(1));
          continue;
        }
        ID a = value(node.a), b = value(node.b);
        // An untouched subcircuit keeps its gate without a table lookup.
        settle(id, a == node.a && b == node.b ? id : conjunction(a, b));
      }
      pending.pop_back();
    }
    return value(root);
  }

private:
  std::vector<PlanNode> nodes;
  std::vector<uint32_t> firstVariables;
  std::vector<bool> mandatoryLiterals;
  FlatMap<uint64_t, ID> unique;
  FlatMap<uint64_t, std::pair<ID, ID>> cofactors;
  std::vector<uint32_t> restrictStamps;
  std::vector<ID> restrictValues;
  uint32_t restrictGeneration = 0;
};

constexpr uint32_t samplerPlanMagic = 0x504d4153;    // SAMP
constexpr uint32_t samplerTrailerMagic = 0x4e414c50; // PLAN
constexpr uint32_t samplerPlanVersion = 1;
constexpr size_t samplerPlanHeaderSize = 32;
constexpr size_t samplerPlanNodeSize = 16;
constexpr size_t samplerPlanRootSize = 8;
constexpr size_t samplerPlanTrailerSize = 16;

/// Plans are little-endian. The sampler validates and specializes every
/// node on each call, so a word is one load where the host agrees.
inline uint32_t planRead32(const uint8_t *bytes) {
  uint32_t value;
  std::memcpy(&value, bytes, sizeof(value));
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  value = __builtin_bswap32(value);
#endif
  return value;
}

inline uint64_t planRead64(const uint8_t *bytes) {
  uint64_t value;
  std::memcpy(&value, bytes, sizeof(value));
#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
  value = __builtin_bswap64(value);
#endif
  return value;
}

struct SequenceQuery {
  unsigned capture;
  unsigned firstBit;
  unsigned width;
  unsigned elementWidth;
  bool fourState;
  bool signExtend;
};

inline std::optional<SequenceQuery>
readSequenceQuery(const uint8_t *instructions, unsigned index, unsigned count,
                  unsigned assignmentWidth, unsigned captureCount) {
  if (index == 0 || index >= count)
    return std::nullopt;
  const uint8_t *query =
      instructions + size_t(index) * TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  const uint8_t *target = query - TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  if (query[0] != TALOS_RT_RANDOM_INSIDE_SEQUENCE_V2 ||
      (query[1] & ~(TALOS_RT_RANDOM_SEQUENCE_FOUR_STATE |
                    TALOS_RT_RANDOM_SEQUENCE_SIGN_EXTEND)) ||
      planRead32(query + 4) != 1 || planRead32(query + 12) == 0 ||
      target[0] != TALOS_RT_RANDOM_PUSH_VARIABLE_V1)
    return std::nullopt;
  unsigned capture = planRead32(query + 8);
  unsigned firstBit = planRead32(target + 8);
  unsigned width = planRead32(target + 4);
  if (capture >= captureCount || width == 0 || firstBit >= assignmentWidth ||
      width > assignmentWidth - firstBit)
    return std::nullopt;
  return SequenceQuery{capture,
                       firstBit,
                       width,
                       planRead32(query + 12),
                       (query[1] & TALOS_RT_RANDOM_SEQUENCE_FOUR_STATE) != 0,
                       (query[1] & TALOS_RT_RANDOM_SEQUENCE_SIGN_EXTEND) != 0};
}

inline bool isDistExportInstruction(unsigned opcode) {
  return opcode == TALOS_RT_RANDOM_END_DIST_WEIGHT_BIT_V1 ||
         opcode == TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1 ||
         opcode == TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1;
}

struct RowLoop {
  unsigned capture;
  // Words in a row.
  unsigned words;
  // The word of the enclosing row that holds the part of the queue, if any.
  unsigned range;
};

inline std::optional<RowLoop> readRowLoop(const uint8_t *instructions,
                                          unsigned index, unsigned count,
                                          unsigned captureCount) {
  if (index >= count)
    return std::nullopt;
  const uint8_t *begin =
      instructions + size_t(index) * TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2;
  RowLoop loop{planRead32(begin + 8), planRead32(begin + 4),
               planRead32(begin + 12)};
  if (begin[0] != TALOS_RT_RANDOM_FOREACH_BEGIN_V2 || begin[1] ||
      loop.capture >= captureCount || !loop.words ||
      loop.words > UINT32_MAX / 64)
    return std::nullopt;
  return loop;
}

/// Checks the order of foreach instructions for each reader of a program, and
/// which values its instructions may use.
class RowLoopSequence {
public:
  RowLoopSequence(const uint8_t *instructions, unsigned count,
                  unsigned captureCount)
      : instructions(instructions), count(count), captureCount(captureCount) {}

  /// Visits an instruction before it changes the stack, which has `depth`
  /// values, `topWidth` the width of the last.
  bool visit(unsigned index, unsigned opcode, unsigned width, unsigned flags,
             unsigned operand, uint64_t auxiliary, size_t depth,
             unsigned topWidth) {
    switch (opcode) {
    case TALOS_RT_RANDOM_FOREACH_BEGIN_V2: {
      auto loop = readRowLoop(instructions, index, count, captureCount);
      if (!loop ||
          (open.empty() ? loop->range != 0
                        : open.back().loop.words < 2 ||
                              loop->range > open.back().loop.words - 2))
        return false;
      open.push_back({*loop, index, depth, temporaries.size()});
      return true;
    }
    case TALOS_RT_RANDOM_PUSH_ROW_V2:
      return !open.empty() && !auxiliary && width &&
             operand < open.back().loop.words &&
             (uint64_t(width) + 63) / 64 <= open.back().loop.words - operand;
    case TALOS_RT_RANDOM_FOREACH_END_V2:
      return width == 1 && auxiliary <= 1 && !open.empty() &&
             operand == open.back().index && close(flags, depth, topWidth);
    case TALOS_RT_RANDOM_END_SOFT_ROWS_V2:
      return open.size() == 1 && open.back().depth == 0 && width &&
             width <= open.back().loop.words && close(flags, depth, topWidth);
    case TALOS_RT_RANDOM_STORE_VALUE_V1:
      temporaries.push_back(true);
      return true;
    case TALOS_RT_RANDOM_LOAD_VALUE_V1:
      return operand < temporaries.size() && temporaries[operand];
    case TALOS_RT_RANDOM_END_HARD_V1:
    case TALOS_RT_RANDOM_END_SOFT_V1:
    case TALOS_RT_RANDOM_END_DIST_GUARD_V1:
      return open.empty();
    default:
      return open.empty() || !isDistExportInstruction(opcode);
    }
  }
  bool complete() const { return open.empty(); }
  /// The FOREACH_BEGIN of the innermost body.
  unsigned begin() const { return open.back().index; }

private:
  struct Body {
    RowLoop loop;
    unsigned index;
    size_t depth, temporaries;
  };

  bool close(unsigned flags, size_t depth, unsigned topWidth) {
    if (flags || depth != open.back().depth + 1 || topWidth != 1)
      return false;
    std::fill(temporaries.begin() + open.back().temporaries, temporaries.end(),
              false);
    open.pop_back();
    return true;
  }

  const uint8_t *instructions;
  unsigned count, captureCount;
  std::vector<Body> open;
  std::vector<bool> temporaries;
};

/// The foreach body that each instruction of a program is in: one plus the
/// index of its FOREACH_BEGIN, or zero. An instruction that begins or ends a
/// body is in the one around it, but END_SOFT_ROWS is in the one it ends.
class RowLoopNesting {
public:
  bool read(const uint8_t *instructions, unsigned count) {
    enclosing.assign(count, 0);
    uint32_t current = 0;
    for (unsigned index = 0; index != count; ++index) {
      unsigned opcode =
          instructions[size_t(index) * TALOS_RT_RANDOM_INSTRUCTION_SIZE_V2];
      bool ends = opcode == TALOS_RT_RANDOM_FOREACH_END_V2 ||
                  opcode == TALOS_RT_RANDOM_END_SOFT_ROWS_V2;
      if (ends && !current)
        return false;
      if (opcode == TALOS_RT_RANDOM_FOREACH_END_V2)
        current = enclosing[current - 1];
      enclosing[index] = current;
      if (opcode == TALOS_RT_RANDOM_END_SOFT_ROWS_V2)
        current = enclosing[current - 1];
      else if (opcode == TALOS_RT_RANDOM_FOREACH_BEGIN_V2)
        current = index + 1;
    }
    return true;
  }
  uint32_t of(unsigned instruction) const { return enclosing[instruction]; }
  /// The inner one of two bodies whose rows one value reads, which has to be
  /// inside the other. Zero stands for a value that reads no row.
  std::optional<uint32_t> inner(uint32_t left, uint32_t right) const {
    if (contains(left, right))
      return right;
    if (contains(right, left))
      return left;
    return std::nullopt;
  }

private:
  bool contains(uint32_t outer, uint32_t body) const {
    while (body > outer)
      body = enclosing[body - 1];
    return body == outer;
  }
  std::vector<uint32_t> enclosing;
};

/// An optional section after the roots lists free fields: a node D and the
/// physical bits [offset, offset + width) of one random field F such that
/// every assignment of D's other inputs, state and mode parameters
/// included, extends to a solution of D by choosing F alone (the projection
/// that eliminates F is true). The compiler proves this once; projecting such
/// a conjunct onto inputs decided before F then needs no work at run time.
constexpr uint32_t samplerFreeFieldMagic = 0x45455246; // FREE
constexpr size_t samplerFreeFieldHeaderSize = 8;
constexpr size_t samplerFreeFieldSize = 16;

struct SamplerPlanView {
  const uint8_t *nodes = nullptr, *roots = nullptr, *freeFields = nullptr;
  uint32_t nodeCount = 0, rootCount = 0, freeFieldCount = 0;
  size_t coreSize = 0;
};

/// END_SOFT priorities are dense from zero and larger values win. Each one
/// has its own instruction, so the instruction count bounds the priorities
/// that one program can name.
class SoftPrioritySet {
public:
  bool insert(uint64_t priority, uint64_t instructions) {
    if (priority >= instructions)
      return false;
    if (priority >= seen.size())
      seen.resize(priority + 1, false);
    seen[priority] = true;
    return true;
  }
  bool contains(uint64_t priority) const {
    return priority < seen.size() && seen[priority];
  }
  bool dense() const {
    return std::find(seen.begin(), seen.end(), false) == seen.end();
  }
  size_t size() const { return seen.size(); }

private:
  std::vector<bool> seen;
};

/// Weight, bound and target roots are contiguous ascending bit sequences per
/// capture or distribution group. Keep validation linear without
/// accepting partial or repeated definitions. A reader that has not parsed
/// the distribution footer passes no group count.
class DistBitSequence {
public:
  DistBitSequence(uint32_t captures, std::optional<uint32_t> groups,
                  bool weighted)
      : captureSeen(captures, false), groups(groups), weighted(weighted) {}
  bool visit(unsigned opcode, unsigned width, unsigned flags, unsigned operand,
             uint64_t bit) {
    if (!isDistExportInstruction(opcode))
      return next == 0;
    bool capture = opcode != TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1;
    if (!weighted || !width || flags ||
        (opcode == TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1 && width != 64) ||
        operand >= (capture ? captureSeen.size() : groups.value_or(UINT32_MAX)))
      return false;
    if (next == 0) {
      bool repeated =
          capture ? captureSeen[operand] : !targetSeen.insert(operand).second;
      if (bit || repeated)
        return false;
      if (capture)
        captureSeen[operand] = true;
      active = opcode;
      owner = operand;
      bits = width;
    }
    if (active != opcode || owner != operand || bits != width || bit != next)
      return false;
    if (++next == bits)
      next = 0;
    return true;
  }
  bool complete() const { return next == 0; }

private:
  std::vector<bool> captureSeen;
  std::unordered_set<uint32_t> targetSeen;
  std::optional<uint32_t> groups;
  bool weighted;
  unsigned active = 0, owner = 0, bits = 0, next = 0;
};

/// Validate the bundle independently of the residual interpreter. All handles
/// are topological, all parameter indices are bounded, and roots correspond
/// one-to-one to end instructions and weight-bit exports. The residual's own
/// validator checks its arithmetic and optional metadata after using coreSize
/// as its byte bound.
inline bool readSamplerPlan(const uint8_t *program, size_t size,
                            const uint32_t *captureWidths,
                            SamplerPlanView &view) {
  if (size < 24 + samplerPlanHeaderSize + samplerPlanTrailerSize)
    return false;
  const uint8_t *trailer = program + size - samplerPlanTrailerSize;
  if (planRead32(trailer) != samplerTrailerMagic ||
      planRead32(trailer + 4) != samplerPlanVersion)
    return false;
  uint64_t planSize = planRead64(trailer + 8);
  if (planSize < samplerPlanHeaderSize ||
      planSize > size - samplerPlanTrailerSize - 24)
    return false;
  size_t coreSize = size - samplerPlanTrailerSize - size_t(planSize);
  const uint8_t *header = program + coreSize;
  uint32_t nodes = planRead32(header + 8), roots = planRead32(header + 12);
  uint32_t width = planRead32(program + 8), captures = planRead32(program + 16);
  uint64_t baseSize = samplerPlanHeaderSize +
                      uint64_t(nodes) * samplerPlanNodeSize +
                      uint64_t(roots) * samplerPlanRootSize;
  if (planRead32(header) != samplerPlanMagic ||
      planRead32(header + 4) != samplerPlanVersion || !nodes ||
      nodes >= (UINT32_MAX / 2) || planRead32(header + 16) != width ||
      planRead32(header + 20) != captures ||
      planRead64(header + 24) != coreSize || planSize < baseSize)
    return false;
  uint32_t freeFields = 0;
  if (planSize != baseSize) {
    const uint8_t *section = header + baseSize;
    if (planSize - baseSize < samplerFreeFieldHeaderSize ||
        planRead32(section) != samplerFreeFieldMagic)
      return false;
    freeFields = planRead32(section + 4);
    if (planSize != baseSize + samplerFreeFieldHeaderSize +
                        uint64_t(freeFields) * samplerFreeFieldSize)
      return false;
  }
  bool wide = program[4] == 2 && program[5] == 0;
  size_t instructionHeader = wide ? 32 : 24;
  uint32_t instructions = planRead32(program + 12);
  if (coreSize < instructionHeader ||
      instructions > (coreSize - instructionHeader) / 16)
    return false;
  const uint8_t *nodeBytes = header + samplerPlanHeaderSize;
  std::vector<bool> physical(width, false), order(width, false);
  bool containers = wide && (planRead32(program + 20) &
                             TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES);
  // One plus the innermost FOREACH_BEGIN whose row a node depends on, or zero.
  std::vector<uint32_t> rows(containers ? nodes : 0);
  RowLoopNesting nesting;
  if (containers && !nesting.read(program + instructionHeader, instructions))
    return false;
  auto rowOf = [&](uint32_t handle) {
    return containers ? rows[handle / 2] : 0;
  };
  for (uint32_t index = 0; index != nodes; ++index) {
    const uint8_t *p = nodeBytes + size_t(index) * samplerPlanNodeSize;
    uint32_t rawOpcode = planRead32(p);
    if (rawOpcode > static_cast<uint32_t>(PlanOpcode::ForEach))
      return false;
    auto opcode = static_cast<PlanOpcode>(rawOpcode);
    uint32_t a = planRead32(p + 4), b = planRead32(p + 8);
    if (planRead32(p + 12))
      return false;
    switch (opcode) {
    case PlanOpcode::Constant:
      if (index || a || b)
        return false;
      break;
    case PlanOpcode::RandomBit:
      if (!index || a >= width || b >= width || physical[a] || order[b])
        return false;
      physical[a] = order[b] = true;
      break;
    case PlanOpcode::CaptureBit:
      if (!index || a >= captures ||
          b >= (captureWidths ? captureWidths[a] : 64))
        return false;
      break;
    case PlanOpcode::Real32FirstBit:
    case PlanOpcode::Real32LastBit:
    case PlanOpcode::Real64FirstBit:
    case PlanOpcode::Real64LastBit:
    case PlanOpcode::Real32From64FirstBit:
    case PlanOpcode::Real32From64LastBit: {
      unsigned precision = realCellPrecision(opcode);
      unsigned coordinateWidth = precision == 32 ? TALOS_RT_REAL32_RANK_BITS
                                                 : TALOS_RT_REAL64_RANK_BITS;
      // These are deterministic state parameters, never sampled witnesses.
      // The low IEEE payload bits of the declared capture name their cell.
      if (!index || a >= captures || b >= coordinateWidth ||
          (captureWidths ? captureWidths[a] : 64) <
              (realCellNarrowed(opcode) ? 64u : precision) ||
          !(planRead32(program + 20) & TALOS_RT_RANDOM_PROGRAM_HAS_REAL))
        return false;
      break;
    }
    case PlanOpcode::InsideSequence:
      if (!index || b || !containers ||
          !readSequenceQuery(program + instructionHeader, a, instructions,
                             width, captures))
        return false;
      break;
    case PlanOpcode::ConstraintEnabled:
      if (!index || a >= 64 || b)
        return false;
      break;
    case PlanOpcode::And:
      if (!index || a / 2 >= index || b / 2 >= index)
        return false;
      if (containers) {
        auto row = nesting.inner(rowOf(a), rowOf(b));
        if (!row)
          return false;
        rows[index] = *row;
      }
      break;
    case PlanOpcode::RowBit: {
      auto loop = containers ? readRowLoop(program + instructionHeader, a,
                                           instructions, captures)
                             : std::nullopt;
      if (!index || !loop || b / 64 >= loop->words)
        return false;
      rows[index] = a + 1;
      break;
    }
    case PlanOpcode::ForEach:
      if (!index || !containers || a / 2 >= index ||
          !readRowLoop(program + instructionHeader, b, instructions,
                       captures) ||
          nesting.inner(rowOf(a), b + 1) != b + 1)
        return false;
      rows[index] = nesting.of(b);
      break;
    }
  }
  if (std::find(physical.begin(), physical.end(), false) != physical.end())
    return false;
  const uint8_t *rootBytes = nodeBytes + size_t(nodes) * samplerPlanNodeSize;
  uint32_t previous = 0, expected = 0;
  DistBitSequence distBits(captures, std::nullopt,
                           planRead32(program + 20) &
                               TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED);
  for (uint32_t index = 0; index != instructions; ++index) {
    const uint8_t *p = program + instructionHeader + size_t(index) * 16;
    uint8_t opcode = p[0];
    unsigned bits = wide ? planRead32(p + 4) : p[1];
    unsigned operand = planRead32(p + (wide ? 8 : 4));
    if (!distBits.visit(opcode, bits, wide ? p[1] : p[2], operand,
                        wide ? planRead32(p + 12) : planRead64(p + 8)))
      return false;
    if ((opcode == TALOS_RT_RANDOM_END_DIST_WEIGHT_BIT_V1 ||
         opcode == TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1) &&
        bits != (captureWidths ? captureWidths[operand] : 64))
      return false;
    // END_HARD, END_SOFT and END_DIST_GUARD are fixed C ABI opcodes.
    if (opcode == TALOS_RT_RANDOM_END_HARD_V1 ||
        opcode == TALOS_RT_RANDOM_END_SOFT_V1 ||
        opcode == TALOS_RT_RANDOM_END_SOFT_ROWS_V2 ||
        opcode == TALOS_RT_RANDOM_END_DIST_GUARD_V1 ||
        isDistExportInstruction(opcode))
      ++expected;
  }
  if (roots != expected || !distBits.complete())
    return false;
  for (uint32_t index = 0; index != roots; ++index) {
    const uint8_t *p = rootBytes + size_t(index) * samplerPlanRootSize;
    uint32_t instruction = planRead32(p), handle = planRead32(p + 4);
    if (instruction >= instructions || (index && instruction <= previous) ||
        handle / 2 >= nodes)
      return false;
    uint8_t opcode = program[instructionHeader + size_t(instruction) * 16];
    if (rowOf(handle) && (opcode != TALOS_RT_RANDOM_END_SOFT_ROWS_V2 ||
                          rowOf(handle) != nesting.of(instruction)))
      return false;
    if (opcode != TALOS_RT_RANDOM_END_HARD_V1 &&
        opcode != TALOS_RT_RANDOM_END_SOFT_V1 &&
        opcode != TALOS_RT_RANDOM_END_SOFT_ROWS_V2 &&
        opcode != TALOS_RT_RANDOM_END_DIST_GUARD_V1 &&
        !isDistExportInstruction(opcode))
      return false;
    previous = instruction;
  }
  const uint8_t *freeBytes = rootBytes + size_t(roots) * samplerPlanRootSize +
                             samplerFreeFieldHeaderSize;
  for (uint32_t index = 0; index != freeFields; ++index) {
    const uint8_t *p = freeBytes + size_t(index) * samplerFreeFieldSize;
    uint32_t handle = planRead32(p), offset = planRead32(p + 4),
             fieldWidth = planRead32(p + 8);
    if (handle / 2 >= nodes || rowOf(handle) || !fieldWidth || offset > width ||
        fieldWidth > width - offset || planRead32(p + 12))
      return false;
  }
  view = {nodeBytes,  rootBytes, freeFields ? freeBytes : nullptr, nodes, roots,
          freeFields, coreSize};
  return true;
}

} // namespace talos::random
