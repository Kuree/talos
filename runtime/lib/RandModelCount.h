//===- RandModelCount.h - Exact finite model counts and sampling ----------===//

#pragma once

#include "talos/Runtime/Runtime.h"

#include "talos/Runtime/RandomSamplerPlan.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace talos::runtime {

/// The bytes that the entries of the solver's tables count for, on every
/// platform the same: the size that they have with 64-bit pointers.
namespace counted {
constexpr uint64_t node = 24, count = 48, word = 8, tableSlot = 40,
                   circuitSlot = 24;
/// An object with a few vectors in it, or an entry of a cache.
constexpr uint64_t object = 256;
} // namespace counted

/// Little-endian words with two stored inline. Every decision-diagram node
/// holds a count and ranking shifts them per input, while the counts of the
/// components a sampler meets rarely exceed 128 bits.
class CountWords {
public:
  static constexpr size_t inlineSize = 2;
  size_t size() const { return count; }
  uint64_t allocatedBytes() const {
    return count > inlineSize ? count * counted::word : 0;
  }
  bool empty() const { return count == 0; }
  uint64_t *begin() { return data(); }
  uint64_t *end() { return data() + count; }
  uint64_t &operator[](size_t index) { return data()[index]; }
  uint64_t operator[](size_t index) const { return data()[index]; }
  uint64_t &back() { return data()[count - 1]; }
  uint64_t back() const { return data()[count - 1]; }
  void push_back(uint64_t value) {
    resize(count + 1);
    back() = value;
  }
  void pop_back() { resize(count - 1); }
  void assign(const uint64_t *first, const uint64_t *last) {
    size_t size = size_t(last - first);
    if (size <= inlineSize) {
      std::copy(first, last, inlineWords);
      heap.clear();
    } else
      heap.assign(first, last);
    count = size;
  }
  void resize(size_t size, uint64_t value = 0) {
    if (size <= inlineSize) {
      if (count > inlineSize) {
        std::copy(heap.begin(), heap.begin() + size, inlineWords);
        heap.clear();
      } else
        std::fill(inlineWords + std::min(count, size), inlineWords + size,
                  value);
    } else {
      if (count <= inlineSize)
        heap.assign(inlineWords, inlineWords + count);
      heap.resize(size, value);
    }
    count = size;
  }

private:
  uint64_t *data() { return count > inlineSize ? heap.data() : inlineWords; }
  const uint64_t *data() const {
    return count > inlineSize ? heap.data() : inlineWords;
  }

  size_t count = 0;
  uint64_t inlineWords[inlineSize] = {};
  std::vector<uint64_t> heap;
};

/// Nonnegative arbitrary-precision cardinalities and integral mass factors.
/// Counts include 2^N for a full N-bit domain, so a fixed-width assignment
/// integer is insufficient.
class ModelCount {
public:
  explicit ModelCount(uint64_t value = 0) {
    if (value)
      words.push_back(value);
  }

  static ModelCount powerOfTwo(unsigned bit) {
    ModelCount value;
    value.words.resize(size_t(bit) / 64 + 1, 0);
    value.words[bit / 64] = uint64_t{1} << (bit % 64);
    return value;
  }

  static ModelCount fromWords(const uint64_t *value, size_t count) {
    ModelCount result;
    if (count)
      result.words.assign(value, value + count);
    result.normalize();
    return result;
  }

  bool zero() const { return words.empty(); }

  uint64_t word(size_t index) const {
    return index < words.size() ? words[index] : 0;
  }

  int compare(const ModelCount &other) const {
    if (words.size() != other.words.size())
      return words.size() < other.words.size() ? -1 : 1;
    for (size_t index = words.size(); index-- != 0;)
      if (words[index] != other.words[index])
        return words[index] < other.words[index] ? -1 : 1;
    return 0;
  }

  ModelCount shifted(unsigned bits) const {
    if (zero())
      return ModelCount();
    ModelCount result;
    size_t offset = bits / 64;
    unsigned shift = bits % 64;
    result.words.resize(words.size() + offset + (shift != 0), 0);
    for (size_t index = 0; index != words.size(); ++index) {
      result.words[index + offset] |= words[index] << shift;
      if (shift)
        result.words[index + offset + 1] |= words[index] >> (64 - shift);
    }
    result.normalize();
    return result;
  }

  ModelCount multiplied(const ModelCount &other) const {
    if (zero() || other.zero())
      return ModelCount();
    ModelCount result;
    result.words.resize(words.size() + other.words.size(), 0);
    for (size_t lhs = 0; lhs != words.size(); ++lhs) {
      uint64_t carry = 0;
      for (size_t rhs = 0; rhs != other.words.size(); ++rhs) {
        unsigned __int128 product =
            static_cast<unsigned __int128>(words[lhs]) * other.words[rhs] +
            result.words[lhs + rhs] + carry;
        result.words[lhs + rhs] = static_cast<uint64_t>(product);
        carry = static_cast<uint64_t>(product >> 64);
      }
      result.words[lhs + other.words.size()] = carry;
    }
    result.normalize();
    return result;
  }

  /// Integer quotient. The caller establishes that the divisor is nonzero.
  /// Distribution normalization uses this only for exact integral factors.
  ModelCount divided(const ModelCount &other) const {
    if (compare(other) < 0)
      return ModelCount();
    unsigned shift = bitWidth() - other.bitWidth();
    ModelCount divisor = other.shifted(shift);
    ModelCount remainder = *this;
    ModelCount quotient;
    quotient.words.resize(size_t(shift) / 64 + 1, 0);
    for (unsigned bit = shift;; --bit) {
      if (remainder.compare(divisor) >= 0) {
        remainder.subtract(divisor);
        quotient.words[bit / 64] |= uint64_t{1} << (bit % 64);
      }
      if (bit == 0)
        break;
      uint64_t carry = 0;
      for (size_t word = divisor.words.size(); word-- != 0;) {
        uint64_t nextCarry = divisor.words[word] << 63;
        divisor.words[word] = (divisor.words[word] >> 1) | carry;
        carry = nextCarry;
      }
      divisor.normalize();
    }
    quotient.normalize();
    return quotient;
  }

  void add(const ModelCount &other) {
    words.resize(std::max(words.size(), other.words.size()), 0);
    uint64_t carry = 0;
    for (size_t index = 0; index != words.size(); ++index) {
      uint64_t rhs = index < other.words.size() ? other.words[index] : 0;
      uint64_t first = words[index] + rhs;
      uint64_t next = first + carry;
      carry = (first < words[index]) || (next < first);
      words[index] = next;
    }
    if (carry)
      words.push_back(carry);
  }

  /// The caller establishes *this >= other.
  void subtract(const ModelCount &other) {
    uint64_t borrow = 0;
    for (size_t index = 0; index != words.size(); ++index) {
      uint64_t rhs = index < other.words.size() ? other.words[index] : 0;
      uint64_t first = words[index] - rhs;
      uint64_t next = first - borrow;
      borrow = (words[index] < rhs) || (first < borrow);
      words[index] = next;
    }
    normalize();
  }

  /// Rejection of ranks outside the exact cardinality avoids modulo bias.
  /// A singleton needs no draw. Rejection probability is always below 1/2.
  static ModelCount randomBelow(const ModelCount &bound,
                                talos_rt_random_state_v1 &state) {
    ModelCount maximum = bound;
    maximum.subtract(ModelCount(1));
    if (maximum.zero())
      return ModelCount();
    unsigned highBits = 64 - __builtin_clzll(maximum.words.back());
    ModelCount rank;
    do {
      rank.words.resize(maximum.words.size());
      for (uint64_t &word : rank.words)
        word = talos_rt_v1_random_state_next64(&state);
      if (highBits != 64)
        rank.words.back() &= (uint64_t{1} << highBits) - 1;
      rank.normalize();
    } while (rank.compare(bound) >= 0);
    return rank;
  }

  unsigned bitWidth() const {
    return zero() ? 0
                  : static_cast<unsigned>((words.size() - 1) * 64 + 64 -
                                          __builtin_clzll(words.back()));
  }

  uint64_t allocatedBytes() const { return words.allocatedBytes(); }

private:
  void normalize() {
    while (!words.empty() && words.back() == 0)
      words.pop_back();
  }

  CountWords words;
};

/// Precomputed sampling ranks, independent of the circuit used to build them.
/// A compact copy can outlive both the counter and its specialized circuit.
class ModelSampler {
public:
  using ID = size_t;

  ModelCount count() const {
    return counts[viewRoot].shifted(levels[nodes[viewRoot].variable]);
  }

  /// Whether the projected relation contains a complete assignment.
  bool contains(const std::vector<bool> &value) const {
    ID current = viewRoot;
    while (current > 1)
      current = value[nodes[current].variable] ? nodes[current].high
                                               : nodes[current].low;
    return current == 1;
  }

  /// Each rank names one legal assignment exactly once. Skipped variables
  /// denote a full cube, whose cardinality is included rather than enumerated.
  std::vector<bool> assignment(ModelCount rank) const {
    std::vector<bool> value = fixedValues;
    ID current = viewRoot;
    for (size_t variable = 0; variable != variableCount; ++variable) {
      if (!sampled[variable])
        continue;
      const Node &node = nodes[current];
      bool skipped = variable < node.variable;
      ID low = skipped ? current : node.low;
      ModelCount lowCount = counts[low].shifted(levels[nodes[low].variable] -
                                                levels[variable] - 1);
      bool high = rank.compare(lowCount) >= 0;
      if (high) {
        rank.subtract(lowCount);
        value[variable] = true;
      }
      if (!skipped)
        current = high ? node.high : node.low;
    }
    return value;
  }

  uint64_t storageBytes() const {
    uint64_t bytes = frameBytes() + nodes.size() * counted::node +
                     counts.size() * counted::count;
    for (const ModelCount &count : counts)
      bytes += count.allocatedBytes();
    return bytes;
  }

  /// Retain only the completed sampling view. Construction caches, dead
  /// nodes, and the source circuit are unnecessary for drawing another rank.
  std::optional<ModelSampler> sampler(uint64_t maxBytes = UINT64_MAX) const {
    auto reached = reachable(viewRoot);
    size_t retained = 2 + std::count(reached.begin() + 2, reached.end(), true);
    uint64_t bytes = frameBytes();
    if (bytes > maxBytes ||
        retained > (maxBytes - bytes) / (counted::node + counted::count))
      return std::nullopt;
    bytes += retained * (counted::node + counted::count);
    for (ID id = 0; id != nodes.size(); ++id) {
      if (id > 1 && !reached[id])
        continue;
      uint64_t allocated = counts[id].allocatedBytes();
      if (allocated > maxBytes - bytes)
        return std::nullopt;
      bytes += allocated;
    }
    ModelSampler result(variableCount);
    result.fixedValues = fixedValues;
    result.sampled = sampled;
    result.levels = levels;
    result.nodes.reserve(retained);
    result.counts.reserve(retained);
    result.nodes.assign(nodes.begin(), nodes.begin() + 2);
    result.counts.assign(counts.begin(), counts.begin() + 2);
    std::vector<ID> renamed(nodes.size());
    renamed[1] = 1;
    for (ID id = 2; id != nodes.size(); ++id) {
      if (!reached[id])
        continue;
      const Node &node = nodes[id];
      renamed[id] = result.nodes.size();
      result.nodes.push_back(
          {node.variable, renamed[node.low], renamed[node.high]});
      result.counts.push_back(counts[id]);
    }
    result.viewRoot = renamed[viewRoot];
    return result;
  }

protected:
  /// The storage besides the nodes and their counts.
  uint64_t frameBytes() const {
    return counted::object + levels.size() * counted::word +
           fixedValues.size() / 8 + sampled.size() / 8;
  }

  explicit ModelSampler(size_t variables)
      : variableCount(variables), fixedValues(variables, false) {}

  struct Node {
    size_t variable;
    ID low, high;
  };

  std::vector<bool> reachable(ID start) const {
    std::vector<bool> reached(nodes.size(), false);
    std::vector<ID> pending{start};
    while (!pending.empty()) {
      ID id = pending.back();
      pending.pop_back();
      if (reached[id])
        continue;
      reached[id] = true;
      if (id > 1) {
        pending.push_back(nodes[id].low);
        pending.push_back(nodes[id].high);
      }
    }
    return reached;
  }

  size_t variableCount;
  ID viewRoot = 0;
  std::vector<bool> fixedValues, sampled;
  std::vector<size_t> levels;
  std::vector<Node> nodes;
  std::vector<ModelCount> counts;
};

/// The bytes that the decision diagrams of one randomize() call take together,
/// with the circuits that they are built from.
class SolverMemory {
public:
  explicit SolverMemory(uint64_t limit) : limit(limit) {}
  bool fits() const { return used <= limit; }
  uint64_t getLimit() const { return limit; }
  uint64_t getUsed() const { return used; }

  /// The part of one diagram. A copy of the diagram takes as much again, but
  /// shares its circuit.
  class Share {
  public:
    Share() = default;
    Share(const Share &other)
        : memory(other.memory), circuit(other.circuit), bytes(other.bytes) {
      if (!memory)
        return;
      memory->used += bytes;
      ++memory->find(circuit).users;
    }
    Share(Share &&other) { swap(other); }
    Share &operator=(Share other) {
      swap(other);
      return *this;
    }
    ~Share() {
      if (!memory)
        return;
      memory->used -= bytes;
      Circuit &entry = memory->find(circuit);
      if (--entry.users == 0) {
        memory->used -= entry.bytes;
        std::swap(entry, memory->circuits.back());
        memory->circuits.pop_back();
      }
    }

    void update(const std::shared_ptr<SolverMemory> &owner, const void *source,
                uint64_t circuitBytes, uint64_t own) {
      if (!memory) {
        memory = owner;
        circuit = source;
        ++memory->find(circuit).users;
      }
      Circuit &entry = memory->find(circuit);
      memory->used += circuitBytes - entry.bytes + own - bytes;
      entry.bytes = circuitBytes;
      bytes = own;
    }

  private:
    void swap(Share &other) {
      std::swap(memory, other.memory);
      std::swap(circuit, other.circuit);
      std::swap(bytes, other.bytes);
    }
    std::shared_ptr<SolverMemory> memory;
    const void *circuit = nullptr;
    uint64_t bytes = 0;
  };

private:
  struct Circuit {
    const void *source;
    uint64_t bytes, users;
  };
  Circuit &find(const void *source) {
    for (Circuit &entry : circuits)
      if (entry.source == source)
        return entry;
    return circuits.emplace_back(Circuit{source, 0, 0});
  }
  /// A call has few circuits at a time.
  std::vector<Circuit> circuits;
  uint64_t used = 0, limit;
};

/// The work that one randomize() call may do on its decision diagrams: a number
/// of steps for all of them, and the bytes that they may take together.
/// Exhaustion is final: every result computed after it is meaningless.
class SolverWork {
public:
  /// The steps that the first walk of a relation takes before other methods
  /// try. Most relations that a walk can finish need fewer.
  static constexpr uint64_t defaultWalkSteps = uint64_t{1} << 24;
  /// The fewest steps of that walk, where an earlier call for the same
  /// constraint needed another method.
  static constexpr uint64_t shortWalkSteps = uint64_t{1} << 18;
  /// The steps of the only walk of a brief attempt.
  static constexpr uint64_t briefWalkSteps = uint64_t{1} << 22;

  SolverWork(uint64_t steps, uint64_t maxBytes,
             uint64_t walkSteps = defaultWalkSteps)
      : walkSteps(walkSteps), remaining(steps),
        memory(std::make_shared<SolverMemory>(maxBytes)) {}

  /// The steps of the first walk of a relation.
  uint64_t walkSteps;
  /// The same for the relations of a call that have work of their own. What
  /// earlier calls needed decides it. The others keep the default, as what a
  /// walk leaves in memory counts for the later ones.
  uint64_t aloneWalkSteps = defaultWalkSteps;
  /// Set where all of this work is for one relation, to build its circuit anew.
  /// Each method to build the diagram then starts afresh with all of the work,
  /// so that whether one succeeds depends neither on their order, which
  /// `walkSteps` decides, nor on anything else that the call has built.
  std::function<void()> restart;
  /// With `restart`: try only what is fast, as the caller knows another way.
  bool brief = false;
  /// Whether a relation whose first walk gave up was built by gates, and
  /// whether one was built by going on with the walk after all.
  bool builtByGates = false, builtByLongWalk = false;

  bool spend(uint64_t steps = 1) {
    remaining -= std::min(remaining, steps);
    return remaining != 0;
  }
  /// Whether a diagram that will take `bytes` may grow so far.
  bool allows(SolverMemory::Share &share, const void *circuit,
              uint64_t circuitBytes, uint64_t bytes) {
    share.update(memory, circuit, circuitBytes, bytes);
    if (!memory->fits()) {
      remaining = 0;
      outOfMemory = true;
    }
    return remaining != 0;
  }
  bool exhausted() const { return remaining == 0; }
  /// Whether the bytes were exhausted, which more steps do not change.
  bool isOutOfMemory() const { return outOfMemory; }
  /// A limit of its own for an attempt that may fail.
  SolverWork part(uint64_t steps) const {
    SolverWork result = *this;
    result.remaining = std::min(remaining, steps);
    return result;
  }
  uint64_t left() const { return remaining; }
  uint64_t maxBytes() const { return memory->getLimit(); }
  uint64_t usedBytes() const { return memory->getUsed(); }

  void giveUp() { remaining = 0; }
  /// Go on after giving up one relation, with at most `steps` for the rest.
  void resume(const SolverWork &before, uint64_t steps) {
    remaining = std::min(before.remaining, steps);
  }

private:
  uint64_t remaining;
  bool outOfMemory = false;
  std::shared_ptr<SolverMemory> memory;
};

/// Exact counts, projections and ranks for a compiler-produced Boolean plan.
/// Shared with bounded compiler preparation. Counters of one randomize() call
/// share its remaining work; a counter without one has no limit.
/// Iterative graph walks also avoid a bit-width-dependent WASM call stack.
class ModelCounter : public ModelSampler {
public:
  ModelCounter(random::BooleanCircuit &circuit,
               const std::vector<random::BooleanCircuit::ID> &variables,
               SolverWork *work = nullptr)
      : ModelSampler(variables.size()), circuit(&circuit), work(work),
        fixed(variableCount, false) {
    nodes.push_back({variableCount, 0, 0});
    nodes.push_back({variableCount, 1, 1});
    circuits.insert(0, 0);
    circuits.insert(1, 1);
  }

  bool build(random::BooleanCircuit::ID predicate) {
    if (work && work->restart)
      return buildAlone(predicate, std::vector<bool>(variableCount, true),
                        /*projecting=*/false);
    root = 1;
    return constrain(predicate);
  }

  /// Build the diagram of a relation to which others are then added, with work
  /// of its own. A walk that needs no more steps than the shortest first walk
  /// is the same after all earlier calls. After anything longer, only the
  /// diagram stays, so that the memory left for the rest does not depend on the
  /// method, which those calls decide.
  bool buildFirst(random::BooleanCircuit::ID predicate) {
    bool complete = build(predicate);
    if (complete && (work->builtByGates || work->builtByLongWalk || tabulated ||
                     aloneSteps >= SolverWork::shortWalkSteps)) {
      settle();
      complete = !constructionExhausted;
    }
    work->restart = nullptr;
    work->walkSteps = SolverWork::defaultWalkSteps;
    return complete;
  }

  /// Build an existential projection directly. Eliminated inputs contribute
  /// Boolean existence, so a satisfying branch can stop their search without
  /// constructing the diagram of every later completion. A nonzero budget
  /// tries retained inputs first; exhaustion leaves the caller free to retry
  /// with the compiler's variable order in a fresh counter.
  bool buildProjection(random::BooleanCircuit::ID predicate,
                       const std::vector<bool> &keep, size_t budget = 0) {
    if (keep.size() != variableCount || nodes.size() != 2)
      return false;
    if (!budget && work && work->restart)
      return buildAlone(predicate, keep, /*projecting=*/true);
    constructionBudget = budget;
    if (budget ? !convert(predicate, root, budget, 0, &keep, true)
               : !convertAny(predicate, root, &keep))
      return false;
    constructionBudget = 0;
    project(keep);
    return !constructionExhausted;
  }

  /// Compiler-only preparation can stop optimizing at a resource budget and
  /// retain the exact Boolean plan. A count is never truncated.
  bool prepareDiagram(random::BooleanCircuit::ID predicate, size_t budget,
                      size_t circuitBudget) {
    constructionBudget = budget;
    bool complete = convert(predicate, root, budget, circuitBudget);
    constructionBudget = 0;
    return complete;
  }

  /// Re-encode a completed decision diagram using the original named inputs.
  /// This is an equivalence-preserving compiler optimization; dead arithmetic
  /// gates can then be omitted from the serialized sampling plan.
  random::BooleanCircuit::ID
  exportDiagram(random::BooleanCircuit &output,
                const std::vector<random::BooleanCircuit::ID> &inputs,
                bool projected = false) const {
    ID start = projected ? viewRoot : root;
    auto reached = reachable(start);
    std::vector<random::BooleanCircuit::ID> exported(nodes.size());
    exported[1] = 1;
    for (ID id = 2; id != reached.size(); ++id)
      if (reached[id]) {
        const Node &node = nodes[id];
        exported[id] = output.conditional(
            inputs[node.variable], exported[node.high], exported[node.low]);
      }
    return exported[start];
  }

  /// Exact, portable identity of the current projected relation. A fixed
  /// variable order and low-before-high postorder make this independent of
  /// graph allocation history. Equal bytes mean equal domains; no hash or
  /// probabilistic fingerprint participates in cyclic-history decisions.
  std::vector<uint8_t> domainSnapshot() const {
    std::vector<uint64_t> names(nodes.size(), UINT64_MAX);
    names[0] = 0;
    names[1] = 1;
    std::vector<ID> order;
    std::vector<std::pair<ID, bool>> pending{{viewRoot, false}};
    while (!pending.empty()) {
      auto [id, visited] = pending.back();
      pending.pop_back();
      if (names[id] != UINT64_MAX)
        continue;
      if (!visited) {
        pending.emplace_back(id, true);
        pending.emplace_back(nodes[id].high, false);
        pending.emplace_back(nodes[id].low, false);
      } else {
        names[id] = order.size() + 2;
        order.push_back(id);
      }
    }
    std::vector<uint8_t> result;
    auto append = [&](uint64_t value) {
      for (unsigned byte = 0; byte != 8; ++byte)
        result.push_back(static_cast<uint8_t>(value >> (byte * 8)));
    };
    append(1); // Snapshot version, independent of the compiler plan format.
    append(variableCount);
    append(names[viewRoot]);
    append(order.size());
    for (ID id : order) {
      append(nodes[id].variable);
      append(names[nodes[id].low]);
      append(names[nodes[id].high]);
    }
    return result;
  }

  /// Cofactor fixed inputs before constructing the relation's diagram. Only
  /// random inputs are counted; compiler parameters were already substituted.
  bool constrain(random::BooleanCircuit::ID predicate) {
    if (std::find(fixed.begin(), fixed.end(), true) != fixed.end())
      predicate = circuit->restrict(predicate, fixedValues, fixed);
    ID relation = 0;
    if (!convertAny(predicate, relation))
      return false;
    root = conjunction(root, relation);
    restrict(fixedValues, fixed);
    return !constructionExhausted;
  }

  /// Conjoin `predicate` unless that empties the relation. A greedy pass over
  /// many preferences tests each against the relation retained so far
  /// without rebuilding it; it defers counting, so project before counting.
  bool conjoinIfSatisfiable(random::BooleanCircuit::ID predicate,
                            bool &retained) {
    if (std::find(fixed.begin(), fixed.end(), true) != fixed.end())
      predicate = circuit->restrict(predicate, fixedValues, fixed);
    ID relation = 0;
    if (!convertAny(predicate, relation))
      return false;
    ID conjoined = conjunction(root, relation);
    retained = conjoined != 0;
    if (retained)
      root = conjoined;
    return !constructionExhausted;
  }

  /// The bytes that the work of this counter takes now.
  uint64_t accountedBytes() {
    reserve();
    return work->usedBytes();
  }

  /// Whether the call may take `copies` of this counter at the same time.
  bool mayCopy(size_t copies = 1) {
    // A copy starts with empty scratch.
    return !work ||
           (reserve(copies * (ownBytes(0) - cone.storageBytes())) && reserve());
  }

  /// Account for a copy of this counter that outlives its construction.
  bool spendCopy() { return !work || work->spend(nodes.size()); }

  /// Reuse a relation from the same compiled sampling plan. Weighted item
  /// combinations share the same input inventory and accepted prefix; importing
  /// their diagrams avoids constructing them again for every Cartesian term.
  bool intersect(const ModelCounter &other) {
    if (circuit != other.circuit || variableCount != other.variableCount ||
        fixed != other.fixed || fixedValues != other.fixedValues)
      return false;
    auto reached = other.reachable(other.root);
    std::vector<ID> imported(other.nodes.size());
    imported[1] = 1;
    for (ID id = 2; id != reached.size(); ++id)
      if (reached[id]) {
        const Node &node = other.nodes[id];
        imported[id] =
            makeNode(node.variable, imported[node.low], imported[node.high]);
      }
    root = conjunction(root, imported[other.root]);
    project(std::vector<bool>(variableCount, true));
    return !constructionExhausted;
  }

  /// Existentially remove other fields before counting a solve-order layer.
  /// A legal projected value contributes one choice regardless of how many
  /// completions it has. Previous choices remain fixed in the original graph.
  void project(const std::vector<bool> &keep) {
    sampled.resize(variableCount);
    levels.assign(variableCount + 1, 0);
    for (size_t index = 0; index != variableCount; ++index) {
      sampled[index] = keep[index] && !fixed[index];
      levels[index + 1] = levels[index] + sampled[index];
    }
    auto reached = reachable(root);
    std::vector<ID> projected(nodes.size());
    projected[1] = 1;
    for (ID id = 2; id != reached.size(); ++id) {
      if (!reached[id])
        continue;
      Node node = nodes[id];
      projected[id] =
          sampled[node.variable]
              ? makeNode(node.variable, projected[node.low],
                         projected[node.high])
              : disjunction(projected[node.low], projected[node.high]);
    }
    viewRoot = projected[root];
    recount();
  }

  /// Cofactor the original relation by an accepted layer, preserving its
  /// constraints on later fields. Projecting this relation again yields the
  /// next conditional distribution rather than the previous projection.
  void restrict(const std::vector<bool> &value,
                const std::vector<bool> &selected) {
    auto reached = reachable(root);
    std::vector<ID> reduced(nodes.size());
    reduced[1] = 1;
    for (ID id = 2; id != reached.size(); ++id) {
      if (!reached[id])
        continue;
      Node node = nodes[id];
      reduced[id] =
          selected[node.variable]
              ? reduced[value[node.variable] ? node.high : node.low]
              : makeNode(node.variable, reduced[node.low], reduced[node.high]);
    }
    root = reduced[root];
    for (size_t index = 0; index != variableCount; ++index)
      if (selected[index]) {
        fixed[index] = true;
        fixedValues[index] = value[index];
      }
    project(std::vector<bool>(variableCount, true));
  }

private:
  void recount() {
    uint64_t room = random::grownSize(counts.size());
    uint64_t added = nodes.size() - std::min<uint64_t>(nodes.size(), room);
    if (nodes.size() > checkedSteps && !reserve(added * countBytes())) {
      // Whoever goes on sees an empty relation until the call gives up.
      constructionExhausted = true;
      root = viewRoot = 0;
      counts.assign({ModelCount(), ModelCount(1)});
      return;
    }
    auto reached = reachable(viewRoot);
    counts.resize(nodes.size());
    counts[0] = ModelCount();
    counts[1] = ModelCount(1);
    // A node is created after its children. Reduced nodes preserve that order.
    for (ID id = 2; id != nodes.size(); ++id) {
      if (!reached[id])
        continue;
      const Node &node = nodes[id];
      counts[id] = counts[node.low].shifted(levels[nodes[node.low].variable] -
                                            levels[node.variable] - 1);
      counts[id].add(counts[node.high].shifted(
          levels[nodes[node.high].variable] - levels[node.variable] - 1));
    }
  }

  struct Key {
    size_t a, b, c;
    bool operator==(const Key &other) const {
      return a == other.a && b == other.b && c == other.c;
    }
  };

  struct Hash {
    size_t operator()(const Key &key) const {
      random::IntegerHash mix;
      return mix(key.a ^ mix(key.b ^ mix(key.c)));
    }
  };

  ID makeNode(size_t variable, ID low, ID high) {
    if (low == high)
      return low;
    auto [found, inserted] =
        unique.insert(Key{variable, low, high}, nodes.size());
    if (inserted)
      nodes.push_back({variable, low, high});
    return *found;
  }

  bool resolved(Key key, ID &result) const {
    if (key.a <= 1 || key.b == key.c) {
      result = key.a == 0 ? key.c : key.b;
      return true;
    }
    if (key.b == 1 && key.c == 0) {
      result = key.a;
      return true;
    }
    const ID *found = cache.find(key);
    if (!found)
      return false;
    result = *found;
    return true;
  }

  ID conditional(ID condition, ID yes, ID no) {
    Key initial{condition, yes, no};
    std::vector<Key> pending{initial};
    ID result = 0;
    while (!pending.empty()) {
      // Diagram products can expand inside one outer conversion step. Count
      // this walk too, so bounded compiler preparation and speculative runtime
      // projection cannot bypass their budget through a large conjunction.
      if (constructionExhausted || !spend() ||
          (constructionBudget && --constructionBudget == 0)) {
        constructionExhausted = true;
        return 0;
      }
      Key key = pending.back();
      if (resolved(key, result)) {
        pending.pop_back();
        continue;
      }
      size_t variable = std::min({nodes[key.a].variable, nodes[key.b].variable,
                                  nodes[key.c].variable});
      auto cofactor = [&](ID id, bool high) {
        const Node &node = nodes[id];
        return node.variable == variable ? (high ? node.high : node.low) : id;
      };
      Key low{cofactor(key.a, false), cofactor(key.b, false),
              cofactor(key.c, false)};
      Key high{cofactor(key.a, true), cofactor(key.b, true),
               cofactor(key.c, true)};
      ID lowResult = 0, highResult = 0;
      if (!resolved(low, lowResult)) {
        pending.push_back(low);
        continue;
      }
      if (!resolved(high, highResult)) {
        pending.push_back(high);
        continue;
      }
      result = makeNode(variable, lowResult, highResult);
      cache.insert(key, result);
      pending.pop_back();
    }
    return result;
  }

  /// Account for a number of steps. Storage only grows by a bounded amount in
  /// each, so it is enough to look at it now and then.
  bool spend(size_t steps = 1) {
    if (!work)
      return true;
    if (!work->spend(steps))
      return false;
    uncheckedSteps += steps;
    return uncheckedSteps < checkedSteps || reserve();
  }

  /// Account for the storage up to the next check, and for `extra` bytes.
  bool reserve(uint64_t extra = 0) {
    if (!work)
      return true;
    uncheckedSteps = 0;
    return work->allows(share, circuit, circuit->storageBytes(checkedSteps),
                        ownBytes(checkedSteps) + extra);
  }

  /// The most that the storage takes while each table grows by `entries`.
  uint64_t ownBytes(size_t entries) const {
    uint64_t capacity = random::grownSize(nodes.size());
    random::GrowingBytes bytes;
    bytes.add(random::grownSize(counts.size()) * countBytes(), false);
    bytes.add(cone.storageBytes(), false);
    bytes.add(capacity * counted::node, nodes.size() + entries > capacity);
    bytes.add(unique.slotCount() * counted::tableSlot, unique.growsBy(entries));
    bytes.add(cache.slotCount() * counted::tableSlot, cache.growsBy(entries));
    bytes.add(circuits.slotCount() * counted::circuitSlot,
              circuits.growsBy(entries));
    return bytes.most();
  }

  /// The most that the count of one node takes.
  uint64_t countBytes() const {
    uint64_t words = (variableCount + 1) / 64 + 1;
    return counted::count +
           (words > CountWords::inlineSize ? words * counted::word : 0);
  }

  ID conjunction(ID a, ID b) { return conditional(a, b, 0); }
  ID disjunction(ID a, ID b) { return conditional(a, 1, b); }
  ID negate(ID a) { return conditional(a, 0, 1); }
  ID exclusiveOr(ID a, ID b) { return conditional(a, negate(b), b); }

  /// Propagate facts through the reachable AND graph in both directions.
  /// Input facts are restored as literals in the diagram. Internal facts may
  /// cut arithmetic cones only while retaining their defining obligations:
  /// a false AND with two unknown children remains a negated-AND frontier.
  /// All other known gates follow from child facts by topological induction.
  bool extractLiterals(random::BooleanCircuit::ID predicate,
                       random::BooleanCircuit::ID &remaining, ID &literals,
                       size_t &budget, size_t circuitBudget,
                       const std::vector<bool> *keep = nullptr) {
    using CircuitID = random::BooleanCircuit::ID;
    remaining = predicate;
    literals = 1;
    if (!circuit->hasMandatoryLiteral(predicate))
      return true;
    const auto &gates = circuit->getNodes();
    constexpr uint32_t absent = UINT32_MAX;
    auto exhausted = [&] {
      return !spend() || (budget && --budget == 0) ||
             (circuitBudget && circuit->getNodes().size() > circuitBudget);
    };
    // Each Shannon frame touches only its reachable cone. Per-gate scratch is
    // indexed by gate and stamped per call: discovering a gate initializes its
    // entries, so a frame never clears or scans arrays sized to the whole,
    // growing circuit. A post-order walk lists every child before its parents
    // for the rebuild below.
    if (cone.stamp.size() < gates.size()) {
      cone.stamp.resize(gates.size(), 0);
      cone.expanded.resize(gates.size(), 0);
      cone.first.resize(gates.size());
      cone.known.resize(gates.size());
      cone.rewritten.resize(gates.size());
    }
    if (++cone.epoch == 0) {
      std::fill(cone.stamp.begin(), cone.stamp.end(), 0);
      std::fill(cone.expanded.begin(), cone.expanded.end(), 0);
      cone.epoch = 1;
    }
    cone.order.clear();
    cone.fanouts.clear();
    // The graph is immutable until every implication reaches a fixed point.
    constexpr uint8_t unknown = 2;
    auto discover = [&](uint32_t index) {
      if (cone.stamp[index] == cone.epoch)
        return;
      cone.stamp[index] = cone.epoch;
      cone.first[index] = absent;
      cone.known[index] = index == 0 ? 0 : unknown;
      cone.rewritten[index] = 0;
    };
    if (exhausted())
      return false;
    discover(predicate / 2);
    cone.stack.assign(1, {predicate / 2, false});
    while (!cone.stack.empty()) {
      auto [index, finished] = cone.stack.back();
      cone.stack.pop_back();
      if (finished) {
        cone.order.push_back(index);
        continue;
      }
      if (cone.expanded[index] == cone.epoch)
        continue;
      cone.expanded[index] = cone.epoch;
      cone.stack.push_back({index, true});
      const auto &gate = gates[index];
      if (index == 0)
        continue;
      if (gate.opcode == random::PlanOpcode::RandomBit) {
        if (gate.b >= variableCount)
          return false;
        continue;
      }
      if (gate.opcode != random::PlanOpcode::And)
        return false;
      for (CircuitID child : {gate.a, gate.b}) {
        if (exhausted())
          return false;
        uint32_t input = child / 2;
        if (cone.fanouts.size() >= absent)
          return false;
        discover(input);
        uint32_t link = cone.fanouts.size();
        cone.fanouts.push_back({index, cone.first[input]});
        cone.first[input] = link;
        if (cone.expanded[input] != cone.epoch)
          cone.stack.push_back({input, false});
      }
    }
    cone.largest = std::max(cone.largest, cone.order.size());
    std::vector<uint32_t> &pending = cone.pending;
    pending.clear();
    auto assign = [&](CircuitID id, bool desired) {
      uint32_t index = id / 2;
      uint8_t value = uint8_t(desired) ^ (id & 1);
      uint8_t &current = cone.known[index];
      if (current != unknown)
        return current == value;
      current = value;
      pending.push_back(index);
      return true;
    };
    auto value = [&](CircuitID id) -> uint8_t {
      uint8_t result = cone.known[id / 2];
      return result == unknown ? unknown : result ^ (id & 1);
    };
    auto propagate = [&](uint32_t index) {
      const auto &gate = gates[index];
      if (gate.opcode != random::PlanOpcode::And)
        return true;
      uint8_t a = value(gate.a), b = value(gate.b);
      if ((a == 0 || b == 0) && !assign(index * 2, false))
        return false;
      if (a == 1 && b == 1 && !assign(index * 2, true))
        return false;
      uint8_t fact = cone.known[index];
      if (fact == 1)
        return assign(gate.a, true) && assign(gate.b, true);
      if (fact == 0)
        return (a != 1 || assign(gate.b, false)) &&
               (b != 1 || assign(gate.a, false));
      return true;
    };
    if (!assign(predicate, true)) {
      remaining = 0;
      return true;
    }
    cone.selected.assign(variableCount, false);
    cone.values.assign(variableCount, false);
    std::vector<bool> &selected = cone.selected, &values = cone.values;
    while (!pending.empty()) {
      if (exhausted())
        return false;
      uint32_t index = pending.back();
      pending.pop_back();
      const auto &gate = gates[index];
      if (gate.opcode == random::PlanOpcode::RandomBit) {
        if (gate.b >= variableCount)
          return false;
        bool bit = cone.known[index] != 0;
        if (selected[gate.b] && values[gate.b] != bit) {
          remaining = 0;
          return true;
        }
        selected[gate.b] = true;
        values[gate.b] = bit;
      }
      if (!propagate(index)) {
        remaining = 0;
        return true;
      }
      for (uint32_t link = cone.first[index]; link != absent;
           link = cone.fanouts[link].next)
        if (!propagate(cone.fanouts[link].parent)) {
          remaining = 0;
          return true;
        }
    }
    // Rebuild unknown gates under the internal facts. Keeping every frontier
    // obligation, rather than replacing the asserted root by true, preserves
    // its exact solutions. Only input facts may leave this circuit as literals.
    // New gates are appended past the cone and never enter its scratch.
    std::vector<CircuitID> frontier;
    auto term = [&](CircuitID id) {
      return cone.rewritten[id / 2] ^ (id & 1);
    };
    for (uint32_t index : cone.order) {
      if (index == 0)
        continue;
      if (exhausted())
        return false;
      auto gate = circuit->getNodes()[index];
      uint8_t fact = cone.known[index];
      CircuitID &rewritten = cone.rewritten[index];
      if (fact != unknown) {
        rewritten = fact;
        if (fact == 0 && gate.opcode == random::PlanOpcode::And &&
            value(gate.a) == unknown && value(gate.b) == unknown)
          frontier.push_back(circuit->conjunction(term(gate.a), term(gate.b)) ^
                             1);
      } else if (gate.opcode == random::PlanOpcode::RandomBit)
        rewritten = selected[gate.b] ? CircuitID(values[gate.b]) : index * 2;
      else if (gate.opcode == random::PlanOpcode::And) {
        CircuitID a = term(gate.a), b = term(gate.b);
        rewritten =
            a == gate.a && b == gate.b ? index * 2 : circuit->conjunction(a, b);
      } else
        rewritten = index * 2;
    }
    remaining = 1;
    for (CircuitID condition : frontier) {
      if (exhausted())
        return false;
      remaining = circuit->conjunction(remaining, condition);
    }
    for (size_t variable = variableCount; variable-- != 0;)
      if (selected[variable] && (!keep || (*keep)[variable]))
        literals = values[variable] ? makeNode(variable, 0, literals)
                                    : makeNode(variable, literals, 0);
    return true;
  }

  /// The steps of each construction by gates.
  static constexpr uint64_t gateSteps = uint64_t{1} << 22;

  /// Convert with the first method that succeeds. The walk of convert() is
  /// quick for most relations but recognizes equal cofactors only by their
  /// circuits, so it can visit every value of a field whose diagram is small.
  /// The other methods build that diagram gate by gate. A reduced diagram in
  /// the order of the inputs is unique, so ranks and with them the values of a
  /// randomize() call do not depend on the method.
  bool convertAny(random::BooleanCircuit::ID predicate, ID &result,
                  const std::vector<bool> *keep = nullptr) {
    if (!work)
      return convert(predicate, result, 0, 0, keep);
    auto attempt = [&](uint64_t steps, auto &&method) {
      SolverWork *whole = work;
      SolverWork part = whole->part(steps);
      uint64_t given = part.left();
      work = &part;
      bool complete = method();
      work = whole;
      constructionExhausted = false;
      if (!whole->spend(given - part.left()))
        constructionExhausted = true;
      return complete && !constructionExhausted;
    };
    if (attempt(work->walkSteps,
                [&] { return convert(predicate, result, 0, 0, keep); }))
      return true;
    for (bool restricted : {true, false})
      for (bool reversed : {false, true})
        if (!constructionExhausted && attempt(gateSteps, [&] {
              return convertByGates(predicate, result, reversed, restricted);
            })) {
          work->builtByGates = true;
          return true;
        }
    // The walk continues with the cofactors that it has already converted.
    if (constructionExhausted || !convert(predicate, result, 0, 0, keep))
      return false;
    work->builtByLongWalk = true;
    return true;
  }

  /// Build the diagram of `predicate`, the only relation of its work, and
  /// project it onto `keep`. The circuit has just been built.
  bool buildAlone(random::BooleanCircuit::ID predicate,
                  const std::vector<bool> &keep, bool projecting) {
    SolverWork *whole = work;
    bool ranOutOfMemory = false;
    auto attempt = [&](uint64_t steps, auto &&method) {
      SolverWork part = whole->part(steps), rest = *whole;
      uint64_t given = part.left();
      work = &part;
      ID relation = 0;
      bool complete = method(relation) && !constructionExhausted;
      ranOutOfMemory = part.isOutOfMemory();
      aloneSteps = given - part.left();
      work = &rest;
      if (complete) {
        root = relation;
        project(keep);
        complete = !constructionExhausted;
      }
      work = whole;
      if (!complete)
        restart();
      return complete;
    };
    auto walk = [&](uint64_t steps) {
      return attempt(steps, [&](ID &relation) {
        return convert(predicate, relation, 0, 0, projecting ? &keep : nullptr);
      });
    };
    std::optional<Table> table = getTable(predicate);
    uint64_t walkSteps =
        whole->brief ? SolverWork::briefWalkSteps : whole->walkSteps;
    // A walk that takes about as long as the table is worth a try before it.
    if (table)
      walkSteps = std::min(walkSteps, std::max(SolverWork::shortWalkSteps,
                                               table->words() >> 10));
    if (walk(walkSteps))
      return true;
    // A longer walk would run out of memory at the same place.
    bool walkCanGoOn = !ranOutOfMemory;
    if (table && attempt(whole->left(), [&](ID &relation) {
          return tabulate(*table, predicate, relation);
        }))
      return tabulated = true;
    if (whole->brief) {
      whole->giveUp();
      constructionExhausted = true;
      return false;
    }
    for (bool restricted : {true, false})
      for (bool reversed : {false, true})
        if (attempt(gateSteps, [&](ID &relation) {
              return convertByGates(predicate, relation, reversed, restricted);
            }))
          return whole->builtByGates = true;
    if (walkCanGoOn && whole->walkSteps < whole->left() && walk(whole->left()))
      return whole->builtByLongWalk = true;
    whole->giveUp();
    constructionExhausted = true;
    return false;
  }

  /// A relation that reads so few inputs through so few gates that evaluating
  /// it for every assignment is cheap. Its diagram is small, but the circuits
  /// of its cofactors can be many.
  struct Table {
    /// The gates, operands first, and the inputs in their order.
    std::vector<uint32_t> gates;
    std::vector<size_t> inputs;
    /// The words of 64 assignments to evaluate, over all gates.
    uint64_t words() const {
      return ((uint64_t(gates.size()) << inputs.size()) + 63) / 64;
    }
  };

  std::optional<Table> getTable(random::BooleanCircuit::ID predicate) const {
    constexpr size_t maxInputs = 32;
    constexpr uint64_t maxWords = uint64_t{1} << 32;
    const auto &gates = circuit->getNodes();
    Table table;
    std::vector<bool> reached(predicate / 2 + 1);
    reached[predicate / 2] = true;
    for (size_t index = reached.size(); --index != 0;) {
      if (!reached[index])
        continue;
      table.gates.push_back(index);
      const auto &gate = gates[index];
      if (gate.opcode == random::PlanOpcode::And) {
        reached[gate.a / 2] = true;
        reached[gate.b / 2] = true;
      } else if (gate.opcode == random::PlanOpcode::RandomBit &&
                 gate.b < variableCount) {
        table.inputs.push_back(gate.b);
        if (table.inputs.size() > maxInputs)
          return std::nullopt;
      } else {
        return std::nullopt;
      }
    }
    if (table.inputs.empty() || table.words() > maxWords)
      return std::nullopt;
    std::reverse(table.gates.begin(), table.gates.end());
    std::sort(table.inputs.begin(), table.inputs.end());
    return table;
  }

  /// Build the diagram from the value of `predicate` for every assignment to
  /// the inputs of `table`. The first input is the most significant bit of the
  /// place of an assignment.
  bool tabulate(const Table &table, random::BooleanCircuit::ID predicate,
                ID &result) {
    // The values of each gate for one block of assignments.
    constexpr size_t blockBits = 12, blockWords = (size_t{1} << blockBits) / 64;
    using Block = std::array<uint64_t, blockWords>;
    const auto &gates = circuit->getNodes();
    std::vector<uint32_t> places(predicate / 2 + 1);
    for (size_t place = 0; place != table.gates.size(); ++place)
      places[table.gates[place]] = place + 1;
    size_t inputCount = table.inputs.size();
    size_t lowInputs = std::min(inputCount, blockBits);
    size_t blockSize = size_t{1} << lowInputs;
    size_t blocks = size_t{1} << (inputCount - lowInputs);
    if (!reserve((table.gates.size() + 1) * sizeof(Block) +
                 blocks * counted::word))
      return false;
    std::vector<Block> values(table.gates.size() + 1);
    std::vector<ID> level(blockSize), blockRoots(blocks);
    // Join the diagrams of `ids`, one for each assignment to the inputs before
    // `end`, until one is left for each assignment to those before `begin`.
    auto join = [&](std::vector<ID> &ids, size_t begin, size_t end) {
      for (size_t input = end; input-- != begin;)
        for (size_t index = 0; index != size_t{1} << (input - begin); ++index) {
          if (!spend())
            return false;
          ids[index] =
              makeNode(table.inputs[input], ids[2 * index], ids[2 * index + 1]);
        }
      return true;
    };
    for (size_t block = 0; block != blocks; ++block) {
      for (size_t place = 0; place != table.gates.size(); ++place) {
        const auto &gate = gates[table.gates[place]];
        Block &value = values[place + 1];
        if (gate.opcode == random::PlanOpcode::RandomBit) {
          size_t bit = table.inputs.end() - 1 -
                       std::lower_bound(table.inputs.begin(),
                                        table.inputs.end(), gate.b);
          for (size_t word = 0; word != blockWords; ++word)
            value[word] =
                bit < 6
                    ? wordOfInput(bit)
                    : -uint64_t(((block * blockWords + word) >> (bit - 6)) & 1);
          continue;
        }
        const Block &left = values[places[gate.a / 2]];
        const Block &right = values[places[gate.b / 2]];
        uint64_t leftSign = -uint64_t(gate.a & 1);
        uint64_t rightSign = -uint64_t(gate.b & 1);
        for (size_t word = 0; word != blockWords; ++word)
          value[word] = (left[word] ^ leftSign) & (right[word] ^ rightSign);
      }
      const Block &value = values[places[predicate / 2]];
      for (size_t index = 0; index != blockSize; ++index)
        level[index] = ((value[index / 64] >> (index % 64)) ^ predicate) & 1;
      if (!join(level, inputCount - lowInputs, inputCount))
        return false;
      blockRoots[block] = level.front();
    }
    values = {};
    if (!join(blockRoots, 0, inputCount - lowInputs))
      return false;
    result = blockRoots.front();
    return true;
  }

  /// The values of the input for bit `bit` of an assignment's place, below 6,
  /// for the 64 assignments of a word.
  static constexpr uint64_t wordOfInput(size_t bit) {
    constexpr uint64_t words[] = {0xaaaaaaaaaaaaaaaa, 0xcccccccccccccccc,
                                  0xf0f0f0f0f0f0f0f0, 0xff00ff00ff00ff00,
                                  0xffff0000ffff0000, 0xffffffff00000000};
    return words[bit];
  }

  /// Keep of the storage only the diagram, whose size does not depend on the
  /// method that built it, and none of the gates.
  void settle() {
    auto reached = reachable(root);
    std::vector<Node> old = std::move(nodes);
    ID oldRoot = root;
    nodes = {old[0], old[1]};
    restart();
    std::vector<ID> renamed(old.size());
    renamed[1] = 1;
    for (ID id = 2; id != reached.size(); ++id)
      if (reached[id])
        renamed[id] = makeNode(old[id].variable, renamed[old[id].low],
                               renamed[old[id].high]);
    root = renamed[oldRoot];
    old = {};
    project(std::vector<bool>(variableCount, true));
  }

  /// Return to the state before anything was built.
  void restart() {
    nodes.resize(2);
    counts.clear();
    root = viewRoot = 0;
    unique = {};
    cache = {};
    circuits = {};
    circuits.insert(0, 0);
    circuits.insert(1, 1);
    cone.clear();
    share = {};
    uncheckedSteps = 0;
    constructionExhausted = false;
    work->restart();
  }

  /// Build the diagram of `predicate` from those of its gates. With
  /// `reversed`, the last input decides first until the diagram is complete.
  /// With `restricted`, the smallest conjuncts come first and each later gate
  /// is built only for the values that they allow.
  bool convertByGates(random::BooleanCircuit::ID predicate, ID &result,
                      bool reversed, bool restricted) {
    using CircuitID = random::BooleanCircuit::ID;
    const auto &gates = circuit->getNodes();
    ModelCounter builder(*circuit, std::vector<CircuitID>(variableCount), work);
    auto place = [&](size_t variable) {
      return reversed ? variableCount - 1 - variable : variable;
    };
    std::vector<CircuitID> conjuncts, pending{predicate};
    std::vector<bool> visited(2 * gates.size(), false);
    while (!pending.empty()) {
      CircuitID id = pending.back();
      pending.pop_back();
      if (visited[id])
        continue;
      visited[id] = true;
      if (restricted && !(id & 1) &&
          gates[id / 2].opcode == random::PlanOpcode::And) {
        if (!spend())
          return false;
        pending.push_back(gates[id / 2].a);
        pending.push_back(gates[id / 2].b);
      } else
        conjuncts.push_back(id);
    }
    // The gates of each conjunct, operands first.
    std::vector<std::vector<uint32_t>> cones;
    std::vector<uint32_t> seen(gates.size(), 0);
    for (size_t index = 0; index != conjuncts.size(); ++index) {
      std::vector<uint32_t> &cone = cones.emplace_back();
      std::vector<uint32_t> stack{conjuncts[index] / 2};
      while (!stack.empty()) {
        uint32_t gate = stack.back();
        stack.pop_back();
        if (gate == 0 || seen[gate] == index + 1)
          continue;
        if (!spend())
          return false;
        seen[gate] = uint32_t(index + 1);
        cone.push_back(gate);
        const auto &node = gates[gate];
        if (node.opcode == random::PlanOpcode::And) {
          stack.push_back(node.a / 2);
          stack.push_back(node.b / 2);
        } else if (node.opcode != random::PlanOpcode::RandomBit ||
                   node.b >= variableCount)
          return false;
      }
      // An operand is created before its gate.
      std::sort(cone.begin(), cone.end());
    }
    std::vector<size_t> order(conjuncts.size());
    for (size_t index = 0; index != order.size(); ++index)
      order[index] = index;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      return cones[a].size() < cones[b].size();
    });
    ID allowed = 1;
    std::vector<ID> built(gates.size(), 0);
    for (size_t index : order) {
      // Every diagram implies `allowed`, so its complement is taken in that.
      auto operand = [&](CircuitID id) {
        ID diagram = id / 2 == 0 ? 0 : built[id / 2];
        return id & 1 ? builder.conditional(diagram, 0, allowed) : diagram;
      };
      for (uint32_t gate : cones[index]) {
        const auto &node = gates[gate];
        built[gate] =
            node.opcode == random::PlanOpcode::And
                ? builder.conjunction(operand(node.a), operand(node.b))
                : builder.conjunction(builder.makeNode(place(node.b), 0, 1),
                                      allowed);
        if (builder.constructionExhausted)
          return false;
      }
      allowed = operand(conjuncts[index]);
      if (builder.constructionExhausted)
        return false;
    }
    // Rename the finished diagram, which also restores the order.
    auto reached = builder.reachable(allowed);
    std::vector<ID> renamed(builder.nodes.size());
    renamed[1] = 1;
    for (ID id = 2; id != reached.size(); ++id) {
      if (!reached[id])
        continue;
      const Node &node = builder.nodes[id];
      ID low = renamed[node.low], high = renamed[node.high];
      size_t variable = place(node.variable);
      renamed[id] = reversed ? conditional(makeNode(variable, 0, 1), high, low)
                             : makeNode(variable, low, high);
      if (constructionExhausted)
        return false;
    }
    result = renamed[allowed];
    return true;
  }

  // Shannon-expand the final predicate, simplifying each cofactor in the
  // compiler's AND graph. Constructing arithmetic BDDs one gate at a time can
  // explode even when a modular product equality has only a handful of roots.
  // This walk prunes impossible prefixes before materializing their children.
  bool convert(random::BooleanCircuit::ID predicate, ID &result,
               size_t budget = 0, size_t circuitBudget = 0,
               const std::vector<bool> *keep = nullptr,
               bool retainedFirst = false) {
    using CircuitID = random::BooleanCircuit::ID;
    struct Frame {
      CircuitID predicate;
      CircuitID remaining = 0;
      ID literals = 1;
      bool propagated = false;
      bool decided = false;
      CircuitID low = 0, high = 0;
    };
    std::vector<Frame> pending{{predicate}};
    std::vector<size_t> firstKept;
    while (!pending.empty()) {
      if (constructionExhausted || !spend() || (budget && --budget == 0) ||
          (circuitBudget && circuit->getNodes().size() > circuitBudget))
        return false;
      Frame &frame = pending.back();
      CircuitID id = frame.predicate;
      if (circuits.contains(id)) {
        pending.pop_back();
        continue;
      }
      // A branch can expose a long forced prefix that was hidden under an
      // OR, notably either sign of a real zero cell. Propagate that prefix
      // before cofactoring its arithmetic decoder one bit at a time. The
      // literal diagram restores every forced input for exact counts and
      // projections; this is simplification, not a restriction of the domain.
      // A decision node of a compiler-prepared diagram already names its
      // cofactors by its first input, which is what the walk would choose.
      if (!frame.propagated) {
        frame.propagated = true;
        frame.remaining = id;
        frame.decided =
            !retainedFirst && circuit->decision(id, circuit->firstVariable(id),
                                                frame.low, frame.high);
        if (!frame.decided &&
            !extractLiterals(id, frame.remaining, frame.literals, budget,
                             circuitBudget, keep))
          return false;
      }
      if (frame.remaining != id) {
        const ID *reduced = circuits.find(frame.remaining);
        if (!reduced) {
          pending.push_back({frame.remaining});
          continue;
        }
        ID conjoined = conjunction(*reduced, frame.literals);
        // An exhausted product returns a placeholder; never memoize it.
        if (constructionExhausted)
          return false;
        circuits.insert(id, conjoined);
        pending.pop_back();
        continue;
      }
      size_t variable = circuit->firstVariable(id);
      if (retainedFirst) {
        // Decide retained inputs first. Once their relevant prefix is fixed,
        // the eliminated suffix needs one witness rather than all completions.
        // Cache one minimum per circuit node, including new cofactors; no
        // variable-width dependency bitmap is built for each node.
        const auto &circuitNodes = circuit->getNodes();
        while (firstKept.size() != circuitNodes.size()) {
          size_t index = firstKept.size();
          const auto &node = circuitNodes[index];
          size_t first = variableCount;
          if (node.opcode == random::PlanOpcode::RandomBit) {
            if (node.b >= variableCount)
              return false;
            if ((*keep)[node.b])
              first = node.b;
          } else if (node.opcode == random::PlanOpcode::And)
            first = std::min(firstKept[node.a / 2], firstKept[node.b / 2]);
          firstKept.push_back(first);
        }
        if (firstKept[id / 2] != variableCount)
          variable = firstKept[id / 2];
      }
      if (variable >= variableCount)
        return false;
      size_t visited = 0;
      CircuitID low = frame.decided
                          ? frame.low
                          : circuit->cofactor(id, variable, false, &visited);
      CircuitID high = frame.decided
                           ? frame.high
                           : circuit->cofactor(id, variable, true, &visited);
      if (visited && !spend(visited))
        return false;
      if (!circuits.contains(low)) {
        pending.push_back({low});
        continue;
      }
      if (keep && !(*keep)[variable] && circuits.at(low) == 1) {
        circuits.insert(id, 1);
        pending.pop_back();
        continue;
      }
      if (!circuits.contains(high)) {
        pending.push_back({high});
        continue;
      }
      ID expanded =
          keep && !(*keep)[variable]
              ? disjunction(circuits.at(low), circuits.at(high))
              : makeNode(variable, circuits.at(low), circuits.at(high));
      if (constructionExhausted)
        return false;
      circuits.insert(id, expanded);
      pending.pop_back();
    }
    result = circuits.at(predicate);
    return !constructionExhausted;
  }

  random::BooleanCircuit *circuit;
  SolverWork *work;
  static constexpr size_t checkedSteps = 4096;
  size_t uncheckedSteps = 0;
  /// The steps of the last method that buildAlone() tried.
  uint64_t aloneSteps = 0;
  /// Whether buildAlone() evaluated the relation for every assignment.
  bool tabulated = false;
  SolverMemory::Share share;
  ID root = 0;
  size_t constructionBudget = 0;
  bool constructionExhausted = false;
  std::vector<bool> fixed;
  random::FlatMap<Key, ID, Hash> unique, cache;
  random::FlatMap<random::BooleanCircuit::ID, ID> circuits;
  // extractLiterals scratch, reused by every Shannon frame and indexed by
  // gate; an entry is valid while the gate's stamp equals the epoch. A copied
  // counter starts with empty scratch instead of copying circuit-sized arrays.
  struct ConeScratch {
    struct Fanout {
      uint32_t parent, next;
    };
    std::vector<uint32_t> stamp, expanded, order, first, pending;
    std::vector<std::pair<uint32_t, bool>> stack;
    std::vector<bool> selected, values;
    std::vector<Fanout> fanouts;
    std::vector<uint8_t> known;
    std::vector<random::BooleanCircuit::ID> rewritten;
    uint32_t epoch = 0;
    /// The gates of the largest cone.
    size_t largest = 0;
    /// Four vectors have a word for each gate of the circuit and one a byte.
    /// The others have entries only for the gates of a cone: a word in `order`
    /// and `pending`, and a pair for each of its operands in `fanouts` and
    /// `stack`.
    uint64_t storageBytes() const {
      constexpr uint64_t gateBytes = 4 * 4 + 1, coneBytes = 2 * 4 + 4 * 8;
      return stamp.size() * gateBytes + largest * coneBytes;
    }
    ConeScratch() = default;
    ConeScratch(const ConeScratch &) {}
    ConeScratch &operator=(const ConeScratch &) { return *this; }
    void clear() {
      ConeScratch empty;
      std::swap(stamp, empty.stamp);
      std::swap(expanded, empty.expanded);
      std::swap(order, empty.order);
      std::swap(first, empty.first);
      std::swap(pending, empty.pending);
      std::swap(stack, empty.stack);
      std::swap(selected, empty.selected);
      std::swap(values, empty.values);
      std::swap(fanouts, empty.fanouts);
      std::swap(known, empty.known);
      std::swap(rewritten, empty.rewritten);
      epoch = 0;
      largest = 0;
    }
  } cone;
};

} // namespace talos::runtime
