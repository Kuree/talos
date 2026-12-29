//===- RandSamplePlan.cpp - Specialize and sample compiler-proved plans
//----===//

#include "RandSamplePlan.h"
#include "RandModelCount.h"
#include "RandSolveOrder.h"
#include "RandSolveWeighted.h"
#include "RandTrialSampler.h"
#include "RealRandom.h"
#include "RuntimeInternal.h"
#include "talos/Runtime/RandomDomain.h"
#include "talos/Runtime/RandomSamplerPlan.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace talos::runtime {
namespace {
using random::BooleanCircuit;
using random::PlanOpcode;
using ID = BooleanCircuit::ID;
using Bits = std::vector<ID>;
constexpr ID missing = BooleanCircuit::missing;

uint16_t read16(const uint8_t *p) {
  return uint16_t(p[0]) | (uint16_t(p[1]) << 8);
}
uint32_t read32(const uint8_t *p) { return random::planRead32(p); }
uint64_t read64(const uint8_t *p) { return random::planRead64(p); }

/// Bits needed to index a permutation of `cardinality` ranks.
unsigned permutationWidth(uint64_t cardinality) {
  unsigned width = 0;
  for (uint64_t remaining = cardinality - 1; remaining; remaining >>= 1)
    ++width;
  return width;
}

uint64_t fieldValue(const std::vector<bool> &bits) {
  uint64_t value = 0;
  for (size_t bit = 0; bit != bits.size(); ++bit)
    value |= uint64_t(bits[bit]) << bit;
  return value;
}

/// The constraint set a cyclic history belongs to: the compiled program and
/// its constraint_mode mask. State values are not part of it; their effect is
/// the legal domain, which changes within one iteration.
uint64_t cyclicIdentity(const uint8_t *program, size_t size,
                        uint64_t constraintMask) {
  uint64_t hash = 0xcbf29ce484222325ull;
  auto mix = [&](uint8_t byte) {
    hash ^= byte;
    hash *= 0x100000001b3ull;
  };
  for (size_t index = 0; index != size; ++index)
    mix(program[index]);
  for (unsigned byte = 0; byte != 8; ++byte)
    mix(static_cast<uint8_t>(constraintMask >> (byte * 8)));
  return hash;
}

/// Persistent randc state between calls, opaque to the caller. The current
/// domain's permutation is (key, position) in the request; this holds the
/// domain it permutes, whether its pass completed, and the values returned
/// in this iteration under earlier domains.
struct CyclicHistory {
  bool present = false;
  bool complete = false;
  uint64_t identity = 0;
  std::vector<uint8_t> segment;
  std::vector<uint32_t> returned;

  static constexpr uint64_t version = 2;

  bool contains(uint64_t value) const {
    return std::binary_search(returned.begin(), returned.end(),
                              static_cast<uint32_t>(value));
  }

  void insert(uint64_t value) {
    auto at = std::lower_bound(returned.begin(), returned.end(),
                               static_cast<uint32_t>(value));
    if (at == returned.end() || *at != value)
      returned.insert(at, static_cast<uint32_t>(value));
  }

  bool read(const uint8_t *bytes, size_t size) {
    *this = CyclicHistory();
    if (size == 0)
      return true;
    size_t offset = 0;
    auto take = [&](uint64_t &value, unsigned width) {
      if (size - offset < width)
        return false;
      value = 0;
      for (unsigned byte = 0; byte != width; ++byte)
        value |= uint64_t(bytes[offset + byte]) << (byte * 8);
      offset += width;
      return true;
    };
    uint64_t tag, flag, segmentSize, count;
    if (!take(tag, 8) || tag != version || !take(identity, 8) ||
        !take(flag, 8) || flag > 1 || !take(segmentSize, 8) ||
        segmentSize > size - offset)
      return false;
    complete = flag;
    segment.assign(bytes + offset, bytes + offset + segmentSize);
    offset += segmentSize;
    if (!take(count, 8) || count > (size - offset) / 4)
      return false;
    returned.resize(count);
    for (uint32_t &value : returned) {
      uint64_t word = 0;
      take(word, 4);
      value = static_cast<uint32_t>(word);
    }
    present = true;
    return offset == size && std::is_sorted(returned.begin(), returned.end()) &&
           std::adjacent_find(returned.begin(), returned.end()) ==
               returned.end();
  }

  std::vector<uint8_t> write() const {
    std::vector<uint8_t> bytes;
    auto put = [&](uint64_t value, unsigned width) {
      for (unsigned byte = 0; byte != width; ++byte)
        bytes.push_back(static_cast<uint8_t>(value >> (byte * 8)));
    };
    put(version, 8);
    put(identity, 8);
    put(complete, 8);
    put(segment.size(), 8);
    bytes.insert(bytes.end(), segment.begin(), segment.end());
    put(returned.size(), 8);
    for (uint32_t value : returned)
      put(value, 4);
    return bytes;
  }

  /// Rebuild the stored domain's diagram from its ModelCounter snapshot.
  bool rebuild(BooleanCircuit &circuit, Bits &inputs, ID &root,
               unsigned width) const {
    size_t offset = 0;
    auto take = [&](uint64_t &value) {
      if (segment.size() - offset < 8)
        return false;
      value = 0;
      for (unsigned byte = 0; byte != 8; ++byte)
        value |= uint64_t(segment[offset + byte]) << (byte * 8);
      offset += 8;
      return true;
    };
    uint64_t tag, variables, rootName, count;
    if (!take(tag) || tag != 1 || !take(variables) || variables != width ||
        !take(rootName) || !take(count) || count > segment.size() / 24)
      return false;
    inputs.clear();
    for (unsigned bit = 0; bit != width; ++bit)
      inputs.push_back(circuit.input(PlanOpcode::RandomBit, bit, bit));
    std::vector<ID> names{0, 1};
    for (uint64_t node = 0; node != count; ++node) {
      uint64_t variable, low, high;
      if (!take(variable) || !take(low) || !take(high) || variable >= width ||
          low >= names.size() || high >= names.size())
        return false;
      names.push_back(
          circuit.conditional(inputs[variable], names[high], names[low]));
    }
    if (rootName >= names.size() || offset != segment.size())
      return false;
    root = names[rootName];
    return true;
  }
};

/// Exact weights enumerate the item combinations of coupled distributions.
/// Beyond this many combinations a solve reports exhausted resources.
constexpr size_t maxDistributionTerms = size_t{1} << 16;

/// The steps that all decision diagrams of one randomize() call may take, some
/// minutes of work, and the bytes that they may take together. For a relation
/// that needs more the call tries assignments, and reports exhausted resources
/// if that finds nothing, instead of using up the machine's memory.
constexpr uint64_t maxSolverSteps = uint64_t{1} << 32;
constexpr uint64_t maxDiagramBytes = uint64_t{1} << 30;
/// The bytes for a relation that a distribution takes part in, which no trials
/// can solve.
constexpr uint64_t maxDistributionBytes =
    std::min<uint64_t>(uint64_t{3} << 30, SIZE_MAX / 4);

/// Drops the gates that a diagram leaves in a circuit, if they are many. No
/// handle of a gate that was created after the mark may be used later.
class CircuitMark {
public:
  explicit CircuitMark(BooleanCircuit &circuit)
      : circuit(circuit), gates(circuit.getNodes().size()) {}
  CircuitMark(const CircuitMark &) = delete;
  CircuitMark &operator=(const CircuitMark &) = delete;
  ~CircuitMark() { drop(); }
  void drop() {
    constexpr size_t many = size_t{1} << 20;
    if (circuit.getNodes().size() - gates > many)
      circuit.truncate(gates);
  }

private:
  BooleanCircuit &circuit;
  size_t gates;
};

/// The diagram of a relation over the circuit of the call, for one that others
/// are added to. It has its own steps and bytes, so that whether they suffice
/// depends neither on the other relations of the call nor on earlier calls.
class PartDiagram {
public:
  PartDiagram(BooleanCircuit &circuit, const Bits &bits, SolverWork &call,
              uint64_t bytes)
      : call(call), work(maxSolverSteps, bytes, call.aloneWalkSteps),
        counter(circuit, bits, &work) {
    work.restart = [&circuit, gates = circuit.getNodes().size()] {
      circuit.truncate(gates);
    };
  }
  PartDiagram(const PartDiagram &) = delete;
  PartDiagram &operator=(const PartDiagram &) = delete;

  /// Build the diagram of `relation` and tell the next calls how. Every gate
  /// that is newer than this object is invalid after it.
  bool build(ID relation) {
    bool built = counter.buildFirst(relation);
    call.builtByGates |= work.builtByGates;
    call.builtByLongWalk |= work.builtByLongWalk;
    return built;
  }

private:
  SolverWork &call;

public:
  SolverWork work;
  ModelCounter counter;
};

/// Union-find over relation inputs. A circuit node's representative is one
/// input of its support; computing it unites that whole support. With
/// `within`, only the selected inputs count as support; the others connect
/// nothing, as if they were constants.
class InputPartition {
public:
  static constexpr size_t none = SIZE_MAX;

  InputPartition(const BooleanCircuit &circuit, size_t inputs,
                 const std::vector<bool> *within = nullptr)
      : circuit(circuit), within(within), parent(inputs),
        representatives(circuit.getNodes().size(), unknown) {
    std::iota(parent.begin(), parent.end(), size_t{0});
  }

  size_t find(size_t input) {
    while (parent[input] != input)
      input = parent[input] = parent[parent[input]];
    return input;
  }

  size_t unite(size_t a, size_t b) {
    if (a == none || b == none)
      return a == none ? b : a;
    a = find(a);
    b = find(b);
    parent[std::max(a, b)] = std::min(a, b);
    return std::min(a, b);
  }

  /// Unite the inputs `id` reads; returns one of them, or none for a
  /// constant.
  size_t join(ID id) {
    std::vector<size_t> pending{id / 2};
    while (!pending.empty()) {
      size_t node = pending.back();
      if (representatives[node] != unknown) {
        pending.pop_back();
        continue;
      }
      const auto &plan = circuit.getNodes()[node];
      if (plan.opcode == PlanOpcode::RandomBit)
        representatives[node] = !within || (*within)[plan.b] ? plan.b : none;
      else if (plan.opcode != PlanOpcode::And)
        representatives[node] = none;
      else if (representatives[plan.a / 2] == unknown)
        pending.push_back(plan.a / 2);
      else if (representatives[plan.b / 2] == unknown)
        pending.push_back(plan.b / 2);
      else
        representatives[node] =
            unite(representatives[plan.a / 2], representatives[plan.b / 2]);
    }
    return representatives[id / 2];
  }

private:
  static constexpr size_t unknown = SIZE_MAX - 1;
  const BooleanCircuit &circuit;
  const std::vector<bool> *within;
  std::vector<size_t> parent;
  std::vector<size_t> representatives;
};

/// The inputs, as ordered variable indices, that any of `roots` reads.
std::vector<size_t> circuitSupport(const BooleanCircuit &circuit,
                                   const std::vector<ID> &roots) {
  std::vector<size_t> support;
  std::vector<bool> seen(circuit.getNodes().size(), false);
  std::vector<ID> pending;
  for (ID root : roots)
    pending.push_back(root / 2);
  while (!pending.empty()) {
    ID node = pending.back();
    pending.pop_back();
    if (seen[node])
      continue;
    seen[node] = true;
    const auto &plan = circuit.getNodes()[node];
    if (plan.opcode == PlanOpcode::RandomBit)
      support.push_back(plan.b);
    else if (plan.opcode == PlanOpcode::And) {
      pending.push_back(plan.a / 2);
      pending.push_back(plan.b / 2);
    }
  }
  std::sort(support.begin(), support.end());
  return support;
}

/// Per-node scratch reused across walks of a growing circuit. A node is
/// marked in the current walk when its stamp equals the walk's generation,
/// so starting a walk costs nothing for the nodes it never visits.
class NodeScratch {
public:
  void begin(size_t nodes) {
    if (stamps.size() < nodes) {
      stamps.resize(nodes, 0);
      values.resize(nodes, 0);
    }
    if (++generation == 0) {
      std::fill(stamps.begin(), stamps.end(), 0);
      generation = 1;
    }
  }
  bool mark(size_t node) {
    if (stamps[node] == generation)
      return false;
    stamps[node] = generation;
    return true;
  }
  ID &value(size_t node) { return values[node]; }

private:
  std::vector<uint32_t> stamps;
  std::vector<ID> values;
  uint32_t generation = 0;
};

/// A relation copied into a circuit of its own whose inputs are its support
/// plus `extra`, numbered in their original order. Decision diagrams, counts
/// and ranks depend only on that order, so they are the original relation's;
/// sizing a ModelCounter by one component instead of every input keeps the
/// work for many independent components linear. Construction records only
/// the shape: the reached gates in postorder, with operands renamed to local
/// positions. Relations of one shape are the same relation over
/// renamed inputs, so a constraint iterated over an array needs one circuit
/// and one diagram for all of its elements. A specialized relation has only
/// random inputs and gates; anything else leaves the copy invalid.
struct LocalRelation {
  std::vector<size_t> originals;
  std::vector<uint32_t> shape;
  BooleanCircuit circuit;
  Bits inputs;
  ID root = 0;
  bool valid = true;

  LocalRelation(const BooleanCircuit &source, ID relation, NodeScratch &scratch,
                const std::vector<size_t> &extra = {}) {
    struct Input {
      size_t original;
      ID node;
    };
    std::vector<Input> inputs;
    const auto &nodes = source.getNodes();
    scratch.begin(nodes.size());
    scratch.mark(0);
    scratch.value(0) = 0;
    // Postorder lists every operand before its gate.
    std::vector<ID> reached;
    std::vector<std::pair<ID, bool>> pending{{relation / 2, false}};
    while (!pending.empty()) {
      auto [node, expanded] = pending.back();
      pending.pop_back();
      if (expanded) {
        reached.push_back(node);
        continue;
      }
      if (!scratch.mark(node))
        continue;
      if (nodes[node].opcode == PlanOpcode::And) {
        pending.push_back({node, true});
        pending.push_back({nodes[node].b / 2, false});
        pending.push_back({nodes[node].a / 2, false});
        continue;
      }
      if (nodes[node].opcode == PlanOpcode::RandomBit)
        inputs.push_back({nodes[node].b, node});
      else
        valid = false;
      reached.push_back(node);
    }
    for (size_t original : extra)
      inputs.push_back({original, missing});
    // Input order defines exact ranks. Use radix ordering for large supports
    // and a fixed-size comparison-sort leaf, so canonicalization is linear
    // in the graph and its inputs, even for very wide free fields. Recording
    // each source node also avoids a binary search per input when emitting
    // the shape below.
    if (inputs.size() <= 32) {
      std::sort(inputs.begin(), inputs.end(),
                [](Input a, Input b) { return a.original < b.original; });
    } else {
      size_t highest = 0;
      for (Input input : inputs)
        highest = std::max(highest, input.original);
      std::vector<Input> ordered(inputs.size());
      for (unsigned shift = 0; highest; shift += 8, highest >>= 8) {
        std::array<size_t, 256> offsets{};
        for (Input input : inputs)
          ++offsets[(input.original >> shift) & 255];
        size_t offset = 0;
        for (size_t &bucket : offsets) {
          size_t count = bucket;
          bucket = offset;
          offset += count;
        }
        for (Input input : inputs)
          ordered[offsets[(input.original >> shift) & 255]++] = input;
        inputs.swap(ordered);
      }
    }
    for (Input input : inputs) {
      if (originals.empty() || originals.back() != input.original)
        originals.push_back(input.original);
      if (input.node != missing)
        scratch.value(input.node) = ID(originals.size() - 1);
    }
    auto rename = [&](ID id) { return scratch.value(id / 2) ^ (id & 1); };
    shape.reserve(reached.size() * 3 + 2);
    shape.push_back(uint32_t(originals.size()));
    for (size_t position = 0; position != reached.size(); ++position) {
      const auto &plan = nodes[reached[position]];
      if (plan.opcode == PlanOpcode::RandomBit) {
        shape.push_back(0);
        shape.push_back(scratch.value(reached[position]));
      } else {
        shape.push_back(1);
        shape.push_back(rename(plan.a));
        shape.push_back(rename(plan.b));
      }
      scratch.value(reached[position]) = ID(position + 1) * 2;
    }
    shape.push_back(rename(relation));
  }

  /// Construct the local circuit from the shape.
  void build() {
    circuit = BooleanCircuit();
    inputs.clear();
    circuit.reserve(shape.size() / 3 + shape.front());
    for (uint32_t index = 0; index != shape.front(); ++index)
      inputs.push_back(circuit.input(PlanOpcode::RandomBit, 0, index));
    std::vector<ID> handles{0};
    auto handle = [&](uint32_t id) { return handles[id / 2] ^ (id & 1); };
    for (size_t at = 1; at + 1 != shape.size();) {
      if (shape[at] == 0) {
        handles.push_back(inputs[shape[at + 1]]);
        at += 2;
      } else {
        handles.push_back(
            circuit.conjunction(handle(shape[at + 1]), handle(shape[at + 2])));
        at += 3;
      }
    }
    root = handle(shape.back());
  }

  uint64_t hash() const {
    uint64_t value = shape.size();
    for (uint32_t word : shape)
      value = random::IntegerHash()(value ^ word);
    return value;
  }
};

/// Fully specialized local relations recur across randomize calls, even when
/// a field moves to another physical offset or a capture cycles through a
/// small domain. Match the complete canonical shape, including input count
/// and complemented root, rather than program addresses or a hash alone.
/// Entries own only immutable rank tables; no source circuit or RNG state
/// survives a call. Worker-local storage needs no lock and is bounded.
class LocalSamplerCache {
public:
  /// The sampler of `local` if its diagram did not exceed `limit` bytes.
  const ModelSampler *find(const LocalRelation &local, uint64_t hash,
                           uint64_t limit) {
    for (auto entry = entries.begin(); entry != entries.end(); ++entry)
      if (entry->hash == hash && entry->limit == limit &&
          entry->shape == local.shape) {
        entries.splice(entries.begin(), entries, entry);
        return &entries.front().sampler;
      }
    return nullptr;
  }

  void remember(const LocalRelation &local, uint64_t hash, uint64_t limit,
                const ModelCounter &counter) {
    size_t shapeBytes = local.shape.size() * sizeof(uint32_t);
    constexpr size_t overhead = counted::object;
    if (shapeBytes > maxBytes - overhead)
      return;
    auto sampler = counter.sampler(maxBytes - overhead - shapeBytes);
    if (!sampler)
      return;
    Entry entry{hash, limit, local.shape, std::move(*sampler), 0};
    entry.bytes = overhead + shapeBytes + entry.sampler.storageBytes();
    if (entry.bytes > maxBytes)
      return;
    while (!entries.empty() &&
           (entries.size() >= maxEntries || bytes > maxBytes - entry.bytes)) {
      bytes -= entries.back().bytes;
      entries.pop_back();
    }
    entries.push_front(std::move(entry));
    bytes += entries.front().bytes;
  }

private:
  static constexpr size_t maxEntries = 64;
  static constexpr size_t maxBytes = size_t{4} << 20;
  struct Entry {
    uint64_t hash, limit;
    std::vector<uint32_t> shape;
    ModelSampler sampler;
    size_t bytes;
  };
  size_t bytes = 0;
  std::list<Entry> entries;
};

/// Relations whose diagrams, projected onto some inputs, exceeded the solver
/// limit, so that later calls do not build them again before they try
/// assignments. An entry holds only for the same circumstances: the results of
/// a call must not depend on the calls before it (IEEE 1800-2023 18.14).
class ExhaustedRelations {
public:
  /// What the outcome depends on besides the relation: the limit in bytes and,
  /// for a diagram over the circuit of the call, the gates and bytes of that.
  using Circumstances = std::array<uint64_t, 3>;

  bool empty() const { return entries.empty(); }
  bool contains(const LocalRelation &local, uint64_t hash,
                const std::vector<bool> &kept,
                const Circumstances &circumstances) const {
    return std::any_of(entries.begin(), entries.end(), [&](const Entry &entry) {
      return entry.hash == hash && entry.kept == kept &&
             entry.circumstances == circumstances && entry.shape == local.shape;
    });
  }

  void remember(const LocalRelation &local, uint64_t hash,
                const std::vector<bool> &kept,
                const Circumstances &circumstances) {
    size_t size = local.shape.size() * sizeof(uint32_t);
    if (size > maxBytes)
      return;
    while (!entries.empty() && bytes > maxBytes - size) {
      bytes -= entries.back().shape.size() * sizeof(uint32_t);
      entries.pop_back();
    }
    entries.push_front({hash, circumstances, kept, local.shape});
    bytes += size;
  }

private:
  static constexpr size_t maxBytes = size_t{4} << 20;
  struct Entry {
    uint64_t hash;
    Circumstances circumstances;
    std::vector<bool> kept;
    std::vector<uint32_t> shape;
  };
  size_t bytes = 0;
  std::list<Entry> entries;
};

/// The diagram of one relation, which has its own steps and bytes: whether it
/// exceeds the solver limit depends on nothing else in the call. A worker
/// builds one at a time.
class LocalDiagram {
public:
  LocalDiagram(LocalRelation &local, const SolverWork &call, uint64_t bytes,
               uint64_t steps)
      : work(steps, bytes, call.aloneWalkSteps),
        counter((local.build(), local.circuit), local.inputs, &work) {
    work.restart = [&local] { local.build(); };
  }
  LocalDiagram(const LocalDiagram &) = delete;
  LocalDiagram &operator=(const LocalDiagram &) = delete;

  /// Tell the next calls which method built the diagram.
  void report(SolverWork &call) const {
    call.builtByGates |= work.builtByGates;
    call.builtByLongWalk |= work.builtByLongWalk;
  }

  SolverWork work;
  ModelCounter counter;
};

constexpr size_t maxUniformCacheBytes = size_t{4} << 20;

/// The complete bindings of an ordinary uniform request. Include frozen bits
/// rather than the previous mutable assignment, which does not affect the
/// relation. Capture widths delimit their words and participate in identity.
std::optional<std::vector<uint64_t>>
uniformBindings(size_t programSize, const uint64_t *start,
                const uint64_t *mutableMask, size_t assignmentWords,
                uint64_t constraintMask, const uint64_t *captures,
                const uint32_t *captureWidths, size_t captureCount) {
  if (programSize > maxUniformCacheBytes / 2)
    return std::nullopt;
  size_t limit = (maxUniformCacheBytes - programSize) / sizeof(uint64_t);
  if (limit < 3 || assignmentWords > (limit - 3) / 2 ||
      captureCount > (limit - 3 - assignmentWords * 2) / 2)
    return std::nullopt;
  std::vector<uint64_t> result;
  result.reserve(3 + assignmentWords * 2 + captureCount * 2);
  result.insert(result.end(), {constraintMask, assignmentWords, captureCount});
  for (size_t word = 0; word != assignmentWords; ++word) {
    result.push_back(mutableMask[word]);
    result.push_back(start[word] & ~mutableMask[word]);
  }
  size_t offset = 0;
  for (size_t capture = 0; capture != captureCount; ++capture) {
    uint32_t width = captureWidths ? captureWidths[capture] : 64;
    size_t words = (uint64_t(width) + 63) / 64;
    if (result.size() == limit || words > limit - result.size() - 1)
      return std::nullopt;
    result.push_back(width);
    result.insert(result.end(), captures + offset, captures + offset + words);
    offset += words;
  }
  return result;
}

/// The final independent projections, in draw order, after all modes, frozen
/// bits and soft preferences have specialized an unordered uniform request.
/// No borrowed circuit, program address or RNG state is retained here.
struct UniformSelection {
  struct Part {
    std::vector<unsigned> physical;
    ModelSampler sampler;
  };
  std::vector<uint64_t> bindings;
  std::vector<Part> parts;
  size_t programSize;
  size_t partBytes = 0;
  bool available = true;

  size_t storageBytes() const {
    size_t bytes = counted::object + programSize +
                   bindings.size() * counted::word +
                   parts.size() * counted::object + partBytes;
    return bytes;
  }

  void append(const std::vector<size_t> &originals,
              const std::vector<unsigned> &physicalBits,
              const ModelSampler &sampler) {
    if (!available)
      return;
    size_t bytes = storageBytes();
    if (bytes >= maxUniformCacheBytes ||
        originals.size() > (maxUniformCacheBytes - bytes) / sizeof(unsigned)) {
      disable();
      return;
    }
    size_t remaining =
        maxUniformCacheBytes - bytes - originals.size() * sizeof(unsigned);
    auto snapshot = sampler.sampler(remaining);
    if (!snapshot) {
      disable();
      return;
    }
    std::vector<unsigned> physical;
    physical.reserve(originals.size());
    for (size_t input : originals)
      physical.push_back(physicalBits[input]);
    partBytes += physical.size() * sizeof(unsigned) + snapshot->storageBytes();
    parts.push_back({std::move(physical), std::move(*snapshot)});
    if (storageBytes() > maxUniformCacheBytes)
      disable();
  }

  void disable() {
    available = false;
    partBytes = 0;
    std::vector<Part>().swap(parts);
  }

  void sample(const uint64_t *start, const uint64_t *mutableMask,
              size_t assignmentWords, unsigned width,
              talos_rt_random_state_v1 &state, uint64_t *assignment) const {
    talos_rt_random_state_v1 nextState = state;
    std::vector<uint64_t> words(assignmentWords);
    for (size_t word = 0; word != assignmentWords; ++word)
      words[word] = start[word] & ~mutableMask[word];
    for (const Part &part : parts) {
      auto values = part.sampler.assignment(
          ModelCount::randomBelow(part.sampler.count(), nextState));
      for (size_t input = 0; input != values.size(); ++input)
        if (values[input]) {
          unsigned physical = part.physical[input];
          words[physical / 64] |= uint64_t{1} << (physical % 64);
        }
    }
    if (width % 64)
      words.back() &= (uint64_t{1} << (width % 64)) - 1;
    std::copy(words.begin(), words.end(), assignment);
    state = nextState;
  }
};

/// Repeated ordinary requests avoid circuit specialization and partitioning
/// as well as counting. Compare owned program bytes and every binding exactly;
/// even a caller that mutates or reuses a buffer cannot select stale tables.
class UniformSelectionCache {
public:
  const UniformSelection *find(const uint8_t *program, size_t programSize,
                               const std::vector<uint64_t> &bindings) {
    for (auto entry = entries.begin(); entry != entries.end(); ++entry)
      if (entry->program.size() == programSize &&
          entry->selection.bindings == bindings &&
          std::memcmp(entry->program.data(), program, programSize) == 0) {
        entries.splice(entries.begin(), entries, entry);
        return &entries.front().selection;
      }
    return nullptr;
  }

  /// One-off state changes should not copy rank tables. This bounded history
  /// only controls admission; fingerprint collisions can cause extra copies
  /// but never replace the exact comparison used to select a cached request.
  bool repeated(const uint8_t *program, size_t programSize,
                const std::vector<uint64_t> &bindings) {
    uint64_t hash = reinterpret_cast<uintptr_t>(program) ^ programSize;
    for (uint64_t word : bindings)
      hash = random::IntegerHash()(hash ^ word);
    bool found = std::find(recent.begin(), recent.end(), hash) != recent.end();
    recent[nextRecent] = hash;
    nextRecent = (nextRecent + 1) % recent.size();
    return found;
  }

  void remember(const uint8_t *program, UniformSelection selection) {
    if (!selection.available)
      return;
    std::vector<uint8_t> bytes(program, program + selection.programSize);
    size_t size = counted::object + bytes.size() + selection.storageBytes();
    if (size > maxUniformCacheBytes)
      return;
    while (!entries.empty() && (entries.size() >= maxEntries ||
                                usedBytes > maxUniformCacheBytes - size)) {
      usedBytes -= entries.back().bytes;
      entries.pop_back();
    }
    entries.push_front({std::move(bytes), std::move(selection), size});
    usedBytes += size;
  }

private:
  static constexpr size_t maxEntries = 32;
  struct Entry {
    std::vector<uint8_t> program;
    UniformSelection selection;
    size_t bytes;
  };
  size_t usedBytes = 0, nextRecent = 0;
  std::array<uint64_t, 128> recent{};
  std::list<Entry> entries;
};

/// The runtime handles Boolean cofactors and exact ranks only. Arithmetic
/// expressions and their validity predicates were lowered by compiler Z3.
class Formula {
public:
  Formula(BooleanCircuit &circuit, const Bits &bits, SolverWork &work)
      : circuit(circuit), bits(bits), work(work), fixed(bits.size(), false),
        fixedValues(bits.size(), false) {}

  ID predicate() {
    ID result = 1;
    for (ID requirement : requirements)
      result = circuit.conjunction(result, requirement);
    if (std::find(fixed.begin(), fixed.end(), true) != fixed.end())
      result = circuit.restrict(result, fixedValues, fixed);
    return result;
  }

  /// The relation's top-level conjuncts: requirements with the fixed inputs
  /// substituted, split at positive ANDs. Substitution can expose new ones,
  /// such as the body of a guard that an earlier solve-before layer decided.
  /// A contradiction is the single conjunct 0. Substitution adds gates to the
  /// shared circuit.
  std::vector<ID> conjuncts() {
    bool restricted =
        std::find(fixed.begin(), fixed.end(), true) != fixed.end();
    std::vector<ID> result;
    std::vector<ID> pending;
    for (auto requirement = requirements.rbegin();
         requirement != requirements.rend(); ++requirement)
      pending.push_back(restricted
                            ? circuit.restrict(*requirement, fixedValues, fixed)
                            : *requirement);
    while (!pending.empty()) {
      ID id = pending.back();
      pending.pop_back();
      if (id == 0)
        return {0};
      const auto &node = circuit.getNodes()[id / 2];
      if (id == 1)
        continue;
      if (!(id & 1) && node.opcode == PlanOpcode::And) {
        pending.push_back(node.b);
        pending.push_back(node.a);
      } else
        result.push_back(id);
    }
    return result;
  }

  void require(ID predicate) { requirements.push_back(predicate); }
  void push() { checkpoints.push_back(requirements.size()); }
  void pop() {
    requirements.resize(checkpoints.back());
    checkpoints.pop_back();
  }

  /// The relation's projection onto the unfixed inputs that `keep` selects,
  /// as independent relations: each reads only kept inputs, and no two read
  /// the same one. A decision diagram over interleaved independent fields
  /// multiplies their widths, so nothing here builds one over the whole
  /// relation. Conjuncts that share no eliminated input are projected apart,
  /// since existential quantification distributes over a conjunction of
  /// disjoint supports; the projections are then grouped by the kept inputs
  /// they share. A nonzero `retainedFirstBudget` first tries deciding kept
  /// inputs first in each projection (ModelCounter::buildProjection).
  SamplerResult projections(const std::vector<bool> &keep,
                            std::vector<ID> &result,
                            size_t retainedFirstBudget = 0) {
    result.clear();
    std::vector<ID> parts = conjuncts();
    if (parts.size() == 1 && parts.front() == 0)
      return SamplerResult::Unsatisfiable;
    std::vector<bool> kept(bits.size()), eliminated(bits.size());
    for (size_t input = 0; input != bits.size(); ++input) {
      kept[input] = keep[input] && !fixed[input];
      eliminated[input] = !keep[input] && !fixed[input];
    }
    // Each group conjoins its parts; a single part keeps its own handle.
    struct Group {
      ID relation = 1;
      size_t parts = 0;
    };
    std::map<size_t, Group> groups;
    std::vector<ID> projected;
    if (std::find(eliminated.begin(), eliminated.end(), true) ==
        eliminated.end()) {
      projected = std::move(parts);
    } else {
      InputPartition byEliminated(circuit, bits.size(), &eliminated);
      std::vector<size_t> partInputs;
      for (ID part : parts)
        partInputs.push_back(byEliminated.join(part));
      for (size_t index = 0; index != parts.size(); ++index) {
        if (partInputs[index] == InputPartition::none) {
          projected.push_back(parts[index]);
          continue;
        }
        Group &group = groups[byEliminated.find(partInputs[index])];
        group.relation = circuit.conjunction(group.relation, parts[index]);
        ++group.parts;
      }
    }
    for (const auto &entry : groups) {
      const Group &group = entry.second;
      if (group.parts == 1 && leavesFree(group.relation, eliminated))
        continue;
      LocalRelation local(circuit, group.relation, scratch);
      if (!local.valid)
        return SamplerResult::Invalid;
      uint64_t bytes = diagramBytes(local);
      std::vector<bool> localKept;
      Bits originals;
      for (size_t original : local.originals) {
        localKept.push_back(kept[original]);
        originals.push_back(bits[original]);
      }
      // Without a kept input, only whether there is a solution matters.
      if (std::find(localKept.begin(), localKept.end(), true) ==
          localKept.end()) {
        SamplerResult status = exists(local, [&](ModelCounter &counter) {
          return counter.buildProjection(local.root, localKept);
        });
        if (status != SamplerResult::Satisfiable)
          return status;
        continue;
      }
      uint64_t hash = local.hash();
      std::optional<LocalDiagram> diagram;
      if (retainedFirstBudget) {
        diagram.emplace(local, work, bytes, maxSolverSteps);
        if (!diagram->counter.buildProjection(local.root, localKept,
                                              retainedFirstBudget))
          diagram.reset();
      }
      if (!diagram) {
        if (exhaustedRelations().contains(local, hash, localKept, {bytes})) {
          work.giveUp();
          return SamplerResult::Exhausted;
        }
        diagram.emplace(local, work, bytes, maxSolverSteps);
        if (!diagram->counter.buildProjection(local.root, localKept)) {
          exhaustedRelations().remember(local, hash, localKept, {bytes});
          work.giveUp();
          return SamplerResult::Exhausted;
        }
        diagram->report(work);
      }
      const ModelCounter &counter = diagram->counter;
      if (counter.count().zero())
        return SamplerResult::Unsatisfiable;
      ID projection = counter.exportDiagram(circuit, originals, true);
      if (projection != 1)
        projected.push_back(projection);
    }
    InputPartition byKept(circuit, bits.size());
    std::vector<size_t> projectedInputs;
    for (ID part : projected)
      projectedInputs.push_back(byKept.join(part));
    std::map<size_t, ID> components;
    for (size_t index = 0; index != projected.size(); ++index) {
      ID &component =
          components.try_emplace(byKept.find(projectedInputs[index]), 1)
              .first->second;
      component = circuit.conjunction(component, projected[index]);
    }
    for (const auto &component : components)
      result.push_back(component.second);
    return SamplerResult::Satisfiable;
  }

  /// Whether eliminating `eliminated` from `part` leaves a true projection
  /// by a compiler-proved free field: every input of the field is a mutable
  /// input that is eliminated, and frozen inputs outside it are among the
  /// inputs the proof quantifies over.
  bool leavesFree(ID part, const std::vector<bool> &eliminated) const {
    const auto *first = freeFieldIndex.find(part);
    if (!first)
      return false;
    for (size_t index = *first;
         index != freeFields.size() && freeFields[index].node == part;
         ++index) {
      const FreeField &field = freeFields[index];
      bool free = true;
      for (uint32_t bit = field.offset;
           free && bit != field.offset + field.width; ++bit)
        free = ordinals[bit] != SIZE_MAX && eliminated[ordinals[bit]];
      if (free)
        return true;
    }
    return false;
  }

  /// Compiler-proved free fields by the handle their node specializes to,
  /// sorted by handle, and the variable index of each mutable physical bit.
  struct FreeField {
    ID node;
    uint32_t offset, width;
  };
  void setFreeFields(std::vector<FreeField> fields) {
    freeFields = std::move(fields);
    std::stable_sort(
        freeFields.begin(), freeFields.end(),
        [](const FreeField &a, const FreeField &b) { return a.node < b.node; });
    size_t size = 0;
    for (size_t index = 0; index != freeFields.size(); ++index) {
      freeFieldIndex.insert(freeFields[index].node, index);
      size = std::max(size, size_t(freeFields[index].offset) +
                                freeFields[index].width);
    }
    for (unsigned physical : physicalBits)
      size = std::max(size, size_t(physical) + 1);
    ordinals.assign(size, SIZE_MAX);
    for (size_t bit = 0; bit != physicalBits.size(); ++bit)
      ordinals[physicalBits[bit]] = bit;
  }

  /// The inputs that an enabled distribution weights, or none.
  std::vector<bool> distributed;

  /// The bytes that the diagrams may take while that of `local` is built.
  uint64_t diagramBytes(const LocalRelation &local) const {
    bool weights =
        !distributed.empty() &&
        std::any_of(local.originals.begin(), local.originals.end(),
                    [&](size_t input) { return distributed[input]; });
    return weights ? maxDistributionBytes : maxDiagramBytes;
  }

  /// Whether the relation has a solution, which is whether its projection
  /// onto `separators` is nonempty. Inputs that an earlier solve-before layer
  /// decides make good separators: a dynamic array's size guards the
  /// constraint on each element, which leaves the elements independent.
  SamplerResult check(const std::vector<bool> *separators = nullptr) {
    std::vector<ID> relations;
    SamplerResult status = projections(
        separators ? *separators : std::vector<bool>(bits.size(), false),
        relations);
    if (status != SamplerResult::Satisfiable)
      return status;
    for (ID relation : relations) {
      LocalRelation local(circuit, relation, scratch);
      if (!local.valid)
        return SamplerResult::Invalid;
      status = exists(local, [&](ModelCounter &counter) {
        return counter.build(local.root);
      });
      if (status != SamplerResult::Satisfiable)
        return status;
    }
    return SamplerResult::Satisfiable;
  }

  /// Whether `local` has a solution. `build` constructs its diagram. If that
  /// exceeds the solver limit, a solution found by trials answers too.
  template <typename Build>
  SamplerResult exists(LocalRelation &local, Build &&build) {
    uint64_t hash = local.hash(), bytes = diagramBytes(local);
    SolverWork before = work;
    const std::vector<bool> nothing(local.originals.size(), false);
    if (!exhaustedRelations().contains(local, hash, nothing, {bytes})) {
      LocalDiagram diagram(local, work, bytes, maxSolverSteps);
      if (build(diagram.counter)) {
        diagram.report(work);
        return diagram.counter.count().zero() ? SamplerResult::Unsatisfiable
                                              : SamplerResult::Satisfiable;
      }
      exhaustedRelations().remember(local, hash, nothing, {bytes});
    }
    // The answer must not depend on the generator of the process, nor
    // advance it.
    return tryAssignments(local, before, {1, 2, 3, 4}).empty()
               ? SamplerResult::Exhausted
               : SamplerResult::Satisfiable;
  }

  /// Whether the whole diagram of `relation`, to which preferences are added,
  /// exceeded the solver limit in an earlier call.
  bool exceedsLimit(ID relation,
                    const ExhaustedRelations::Circumstances &circumstances) {
    if (relation <= 1 || exhaustedRelations().empty())
      return false;
    LocalRelation local(circuit, relation, scratch);
    return local.valid && exhaustedRelations().contains(local, local.hash(), {},
                                                        circumstances);
  }
  void rememberExceeding(ID relation,
                         const ExhaustedRelations::Circumstances &before) {
    LocalRelation local(circuit, relation, scratch);
    if (local.valid)
      exhaustedRelations().remember(local, local.hash(), {}, before);
  }
  ExhaustedRelations::Circumstances circumstances() const {
    return {work.maxBytes(), circuit.getNodes().size(), circuit.storageBytes()};
  }

  /// Whether `relation`, a part of the constraints, has a solution, after the
  /// diagram of a relation that contains it exceeded the solver limit in work
  /// that began as `before`.
  SamplerResult existsAfter(ID relation, const SolverWork &before) {
    work.resume(before, laterSteps);
    if (relation <= 1)
      return relation ? SamplerResult::Satisfiable
                      : SamplerResult::Unsatisfiable;
    LocalRelation local(circuit, relation, scratch);
    if (!local.valid)
      return SamplerResult::Invalid;
    return exists(local, [&](ModelCounter &counter) {
      return counter.build(local.root);
    });
  }

  /// Whether `relation`, a part of the constraints, has a solution, if trials
  /// or a brief attempt at its diagram tell.
  std::optional<bool> existsBriefly(ID relation) {
    if (relation <= 1)
      return relation != 0;
    LocalRelation local(circuit, relation, scratch);
    if (!local.valid)
      return std::nullopt;
    local.build();
    uint64_t budget = briefTrialGates;
    if (RelationTrials(local.circuit, local.inputs, local.root)
            .sample({1, 2, 3, 4}, budget))
      return true;
    uint64_t hash = local.hash();
    if (exhaustedRelations().contains(local, hash, {}, briefly))
      return std::nullopt;
    LocalDiagram diagram(local, work, maxDiagramBytes, maxSolverSteps);
    diagram.work.brief = true;
    if (diagram.counter.build(local.root))
      return !diagram.counter.count().zero();
    exhaustedRelations().remember(local, hash, {}, briefly);
    return std::nullopt;
  }

  /// The circumstances of a brief attempt. Whether it succeeds decides only
  /// how fast the answer is, so they leave out the rest of the call.
  static constexpr ExhaustedRelations::Circumstances briefly{};
  static constexpr uint64_t briefTrialGates = uint64_t{1} << 26;

  /// The gates that the trials for one relation evaluate, and the steps that a
  /// call may take after it gave up a diagram.
  static constexpr uint64_t trialGates = uint64_t{1} << 32;
  static constexpr uint64_t laterSteps = uint64_t{1} << 28;

  /// A uniform solution of `local`, whose diagram exceeds the solver limit,
  /// or nothing with the work left exhausted.
  std::vector<bool> tryAssignments(LocalRelation &local,
                                   const SolverWork &before,
                                   std::array<uint64_t, 4> seed) {
    // Release the circuit that the diagram extended.
    local.build();
    RelationTrials trials(local.circuit, local.inputs, local.root);
    uint64_t budget = trialGates;
    auto solution = trials.sample(seed, budget);
    if (!solution) {
      work.giveUp();
      return {};
    }
    work.resume(before, laterSteps);
    return std::move(*solution);
  }

  static std::array<uint64_t, 4> trialSeed(talos_rt_random_state_v1 &state) {
    std::array<uint64_t, 4> seed;
    for (uint64_t &word : seed)
      word = talos_rt_v1_random_state_next64(&state);
    return seed;
  }

  /// A uniform choice from the projection of `local` onto `kept` where that
  /// diagram exceeds the solver limit, or nothing with the work left exhausted.
  /// The other inputs of the result are undefined.
  std::vector<bool> tryProjection(LocalRelation &local,
                                  const std::vector<bool> &kept,
                                  const SolverWork &before,
                                  talos_rt_random_state_v1 &state) {
    local.build();
    RelationTrials trials(local.circuit, local.inputs, local.root);
    LocalRelation completed = local;
    work.resume(before, laterSteps);
    SolverWork alone(laterSteps, diagramBytes(local));
    // Nothing if this exceeds the limit as well.
    auto completions =
        [&](const std::vector<bool> &value) -> std::optional<ModelCount> {
      completed.build();
      if (!alone.spend(completed.shape.size()))
        return std::nullopt;
      BooleanCircuit &gates = completed.circuit;
      ID predicate = gates.restrict(completed.root, value, kept);
      if (!predicate)
        return ModelCount();
      for (size_t input = kept.size(); input-- != 0;)
        if (kept[input])
          predicate = gates.conjunction(
              completed.inputs[input] ^ ID(!value[input]), predicate);
      ModelCounter counter(gates, completed.inputs, &alone);
      if (!counter.build(predicate) || alone.exhausted())
        return std::nullopt;
      return counter.count();
    };
    auto value = sampleProjection(trials, kept, trialGates, completions, state);
    if (value)
      return std::move(*value);
    work.giveUp();
    return {};
  }

  /// Fix the unfixed inputs that `keep` selects like choose(), where the
  /// projection onto them as a whole exceeds the solver limit.
  SamplerResult chooseByTrials(const std::vector<bool> &keep,
                               const SolverWork &before,
                               talos_rt_random_state_v1 &state) {
    work.resume(before, laterSteps);
    std::vector<ID> parts = conjuncts();
    InputPartition byInput(circuit, bits.size());
    std::vector<size_t> partInputs;
    for (ID part : parts)
      partInputs.push_back(byInput.join(part));
    std::map<size_t, ID> relations;
    for (size_t index = 0; index != parts.size(); ++index) {
      if (partInputs[index] == InputPartition::none)
        return SamplerResult::Invalid;
      ID &relation = relations.try_emplace(byInput.find(partInputs[index]), 1)
                         .first->second;
      relation = circuit.conjunction(relation, parts[index]);
    }
    std::vector<bool> open(bits.size());
    for (size_t input = 0; input != bits.size(); ++input)
      open[input] = keep[input] && !fixed[input];
    for (const auto &entry : relations) {
      LocalRelation local(circuit, entry.second, scratch);
      if (!local.valid)
        return SamplerResult::Invalid;
      std::vector<bool> kept;
      for (size_t original : local.originals)
        kept.push_back(open[original]);
      if (std::find(kept.begin(), kept.end(), true) == kept.end()) {
        SamplerResult status = exists(local, [&](ModelCounter &counter) {
          return counter.buildProjection(local.root, kept);
        });
        if (status != SamplerResult::Satisfiable)
          return status;
        continue;
      }
      uint64_t hash = local.hash();
      SolverWork start = work;
      std::vector<bool> value;
      uint64_t bytes = diagramBytes(local);
      if (!exhaustedRelations().contains(local, hash, kept, {bytes})) {
        LocalDiagram diagram(local, work, bytes, maxSolverSteps);
        if (diagram.counter.buildProjection(local.root, kept)) {
          diagram.report(work);
          ModelCount count = diagram.counter.count();
          if (count.zero())
            return SamplerResult::Unsatisfiable;
          value =
              diagram.counter.assignment(ModelCount::randomBelow(count, state));
        } else {
          exhaustedRelations().remember(local, hash, kept, {bytes});
        }
      }
      if (value.empty())
        value = tryProjection(local, kept, start, state);
      if (value.empty())
        return SamplerResult::Exhausted;
      for (size_t input = 0; input != kept.size(); ++input)
        if (kept[input]) {
          size_t original = local.originals[input];
          fixed[original] = true;
          fixedValues[original] = value[input];
          open[original] = false;
        }
    }
    for (size_t input = 0; input != bits.size(); ++input)
      if (open[input]) {
        fixed[input] = true;
        fixedValues[input] = talos_rt_v1_random_state_next64(&state) & 1;
      }
    return SamplerResult::Satisfiable;
  }

  static ExhaustedRelations &exhaustedRelations() {
    thread_local ExhaustedRelations relations;
    return relations;
  }

  /// Fix the unfixed inputs that `keep` selects to a uniform choice from the
  /// relation's projection onto them. Independent projections are chosen
  /// one at a time: a uniform choice from their product is a uniform choice
  /// from each (IEEE 1800-2023 18.5.9 permits any solving order with the
  /// same outcome). Kept inputs that no constraint reads are chosen with the
  /// first projection, so a relation that does not separate consumes the
  /// same draws as a single decision diagram of it. With `satisfiable`, the
  /// relation is known to have a solution, so choosing no input needs no
  /// projection; otherwise the projection also decides that.
  SamplerResult choose(const std::vector<bool> &keep,
                       talos_rt_random_state_v1 &state,
                       bool satisfiable = false) {
    bool open = false;
    for (size_t input = 0; input != bits.size() && !open; ++input)
      open = keep[input] && !fixed[input];
    if (!open && satisfiable)
      return SamplerResult::Satisfiable;
    std::vector<ID> relations;
    SolverWork whole = work;
    SamplerResult status = projections(keep, relations);
    if (work.exhausted()) {
      if (prepared)
        prepared->disable();
      return chooseByTrials(keep, whole, state);
    }
    if (status != SamplerResult::Satisfiable)
      return status;
    std::vector<LocalRelation> locals;
    std::vector<bool> unconstrained(bits.size());
    for (size_t input = 0; input != bits.size(); ++input)
      unconstrained[input] = keep[input] && !fixed[input];
    for (ID relation : relations) {
      locals.emplace_back(circuit, relation, scratch);
      if (!locals.back().valid)
        return SamplerResult::Invalid;
      for (size_t input : locals.back().originals)
        unconstrained[input] = false;
    }
    std::vector<size_t> extra;
    for (size_t input = 0; input != bits.size(); ++input)
      if (unconstrained[input])
        extra.push_back(input);
    if (!extra.empty()) {
      if (locals.empty())
        locals.emplace_back(circuit, 1, scratch, extra);
      else
        locals.front() =
            LocalRelation(circuit, relations.front(), scratch, extra);
    }
    // Constraints iterated over an array give many components of one local
    // shape; each distinct relation is built and counted once.
    struct Built {
      LocalRelation *local;
      std::unique_ptr<LocalDiagram> diagram;
      std::optional<ModelSampler> compact;
      const ModelSampler &sampler() const {
        return compact ? *compact : diagram->counter;
      }
    };
    std::vector<Built> built;
    std::unordered_map<uint64_t, std::vector<size_t>> shapes;
    // The diagrams that wait for another relation of their shape take a
    // bounded part of the memory, the larger ones without what only their
    // construction needs. One that is still too large stays
    // until another relation needs the memory.
    constexpr uint64_t maxBuiltBytes = maxDiagramBytes / 4;
    uint64_t builtBytes = 0;
    Built large{};
    auto isFor = [&](const Built &entry, const LocalRelation &local,
                     uint64_t bytes) {
      return entry.local && entry.local->shape == local.shape &&
             diagramBytes(*entry.local) == bytes;
    };
    thread_local LocalSamplerCache cachedSamplers;
    auto dropLarge = [&] {
      if (!large.local)
        return;
      large.diagram.reset();
      large.local->circuit = BooleanCircuit();
      large.local = nullptr;
    };
    for (LocalRelation &local : locals) {
      uint64_t hash = local.hash(), bytes = diagramBytes(local);
      const ModelSampler *sampler = cachedSamplers.find(local, hash, bytes);
      const std::vector<bool> everything(local.originals.size(), true);
      SolverWork before = work;
      bool tried = !sampler && exhaustedRelations().contains(
                                   local, hash, everything, {bytes});
      if (!sampler && !tried) {
        std::vector<size_t> &candidates = shapes[hash];
        auto same = std::find_if(
            candidates.begin(), candidates.end(),
            [&](size_t index) { return isFor(built[index], local, bytes); });
        if (same != candidates.end()) {
          sampler = &built[*same].sampler();
        } else if (isFor(large, local, bytes)) {
          sampler = &large.sampler();
        } else {
          dropLarge();
          auto diagram = std::make_unique<LocalDiagram>(local, work, bytes,
                                                        maxSolverSteps);
          if (!diagram->counter.build(local.root)) {
            exhaustedRelations().remember(local, hash, everything, {bytes});
            tried = true;
          } else {
            diagram->report(work);
            cachedSamplers.remember(local, hash, bytes, diagram->counter);
            uint64_t size = diagram->counter.accountedBytes();
            uint64_t left = maxBuiltBytes - builtBytes;
            Built entry{&local, std::move(diagram), std::nullopt};
            if (size > left) {
              entry.compact = entry.diagram->counter.sampler(left);
              if (entry.compact) {
                size = entry.compact->storageBytes();
                entry.diagram.reset();
                local.circuit = BooleanCircuit();
              }
            }
            if (size > left) {
              large = std::move(entry);
              sampler = &large.sampler();
            } else {
              builtBytes += size;
              candidates.push_back(built.size());
              built.push_back(std::move(entry));
              sampler = &built.back().sampler();
            }
          }
        }
      }
      if (tried) {
        dropLarge();
        talos_rt_random_state_v1 next = state;
        std::vector<bool> value =
            tryAssignments(local, before, trialSeed(next));
        if (value.empty())
          return SamplerResult::Exhausted;
        state = next;
        if (prepared)
          prepared->disable();
        for (size_t input = 0; input != local.originals.size(); ++input) {
          fixed[local.originals[input]] = true;
          fixedValues[local.originals[input]] = value[input];
        }
        local.circuit = BooleanCircuit();
        continue;
      }
      ModelCount count = sampler->count();
      if (count.zero())
        return SamplerResult::Unsatisfiable;
      if (prepared)
        prepared->append(local.originals, physicalBits, *sampler);
      std::vector<bool> value =
          sampler->assignment(ModelCount::randomBelow(count, state));
      for (size_t input = 0; input != local.originals.size(); ++input) {
        fixed[local.originals[input]] = true;
        fixedValues[local.originals[input]] = value[input];
      }
    }
    return SamplerResult::Satisfiable;
  }

  /// Choose every unfixed input, one solve-before layer at a time (IEEE
  /// 1800-2023 18.5.9), then the rest jointly. An auxiliary target bit is
  /// decided with the last of its inputs. A layer chosen from a projection
  /// leaves a satisfiable relation.
  SamplerResult layered(unsigned width, const uint64_t *masks,
                        size_t layerCount, talos_rt_random_state_v1 &state) {
    size_t words = (uint64_t(width) + 63) / 64;
    bool satisfiable = false;
    for (size_t layer = 0; layer != layerCount; ++layer) {
      std::vector<bool> keep(bits.size(), false);
      for (size_t bit = 0; bit != bits.size(); ++bit)
        keep[bit] = !fixed[bit] && physicalBits[bit] < width &&
                    ((masks[layer * words + physicalBits[bit] / 64] >>
                      (physicalBits[bit] % 64)) &
                     1);
      for (size_t bit = 0; bit != bits.size(); ++bit)
        if (physicalBits[bit] >= width)
          keep[bit] =
              !fixed[bit] &&
              std::all_of(
                  auxiliarySupport[bit].begin(), auxiliarySupport[bit].end(),
                  [&](size_t input) { return fixed[input] || keep[input]; });
      SamplerResult status = choose(keep, state, satisfiable);
      if (status != SamplerResult::Satisfiable)
        return status;
      satisfiable = true;
    }
    return choose(std::vector<bool>(bits.size(), true), state, satisfiable);
  }

  // Distribution metadata contains concrete, at-most-64-bit interval bounds.
  // These short Boolean comparisons specialize that metadata without any
  // bit-vector solver or arithmetic interpreter in the target runtime.
  ID atLeast(const Bits &field, uint64_t lower) {
    ID result = 1;
    for (size_t bit = 0; bit != field.size(); ++bit)
      result = ((lower >> bit) & 1) ? circuit.conjunction(field[bit], result)
                                    : circuit.disjunction(field[bit], result);
    return result;
  }
  ID atMost(const Bits &field, uint64_t upper) {
    ID result = 1;
    for (size_t bit = 0; bit != field.size(); ++bit)
      result = ((upper >> bit) & 1)
                   ? circuit.disjunction(field[bit] ^ 1, result)
                   : circuit.conjunction(field[bit] ^ 1, result);
    return result;
  }

  /// Cyclic sampling (IEEE 1800-2023 18.4.2). An iteration returns each
  /// legal value at most once and ends when none of the values it has not
  /// returned satisfies the constraints; a different constraint set (program
  /// or constraint_mode mask) starts a new one. While the legal domain is
  /// unchanged, values follow a keyed permutation of its ranks, so the
  /// history is constant size. When the domain changes, for example because
  /// a state variable or an earlier cyclic field changed, the values the
  /// permutation returned move to an explicit list and a new permutation of
  /// the new domain skips them.
  SamplerResult cyclic(CyclicSampleRequest &request, uint64_t identity,
                       unsigned width, const uint64_t *start,
                       const uint64_t *mutableMask,
                       talos_rt_random_state_v1 &state, uint64_t *output) {
    if (request.width == 0 || request.width > 32 || request.offset > width ||
        request.width > width - request.offset)
      return SamplerResult::Invalid;
    for (unsigned bit = 0; bit != request.width; ++bit)
      if (!((mutableMask[(request.offset + bit) / 64] >>
             ((request.offset + bit) % 64)) &
            1))
        return SamplerResult::Invalid;
    std::vector<bool> keep(bits.size(), false);
    for (size_t bit = 0; bit != bits.size(); ++bit)
      keep[bit] = physicalBits[bit] >= request.offset &&
                  physicalBits[bit] - request.offset < request.width;
    // Sparse domains often benefit from deciding the cyclic bits first.
    // Broad arithmetic projections may need the compiler's interleaving; a
    // bounded attempt falls back to constructing the exact relation there.
    // Components without a cyclic bit only need a solution.
    std::vector<ID> relations;
    SamplerResult status = projections(keep, relations, 4096);
    if (status != SamplerResult::Satisfiable)
      return status;
    ID cyclicRelation = 1;
    for (ID relation : relations)
      cyclicRelation = circuit.conjunction(cyclicRelation, relation);
    PartDiagram part(circuit, bits, work, maxDiagramBytes);
    ModelCounter &completions = part.counter;
    if (part.build(cyclicRelation))
      completions.project(keep);
    if (part.work.exhausted()) {
      work.giveUp();
      return SamplerResult::Exhausted;
    }
    if (completions.count().zero())
      return SamplerResult::Unsatisfiable;

    // Rebuild only the projected field in a fixed physical-bit order. The
    // compiler may choose a different input order for another plan; equal
    // legal domains must still have identical snapshots and rank maps.
    BooleanCircuit domainCircuit;
    Bits domainBits;
    for (unsigned bit = 0; bit != request.width; ++bit)
      domainBits.push_back(
          domainCircuit.input(PlanOpcode::RandomBit, bit, bit));
    Bits renamed(bits.size(), 0);
    for (size_t bit = 0; bit != bits.size(); ++bit)
      if (keep[bit])
        renamed[bit] = domainBits[physicalBits[bit] - request.offset];
    ID predicate = completions.exportDiagram(domainCircuit, renamed, true);
    ModelCounter domain(domainCircuit, domainBits, &work);
    if (!domain.build(predicate))
      return SamplerResult::Invalid;
    uint64_t cardinality = domain.count().word(0);
    if (!cardinality || cardinality > (uint64_t{1} << request.width))
      return SamplerResult::Invalid;
    CyclicHistory history;
    if (!history.read(request.previousDomain, request.previousDomainSize))
      return SamplerResult::Invalid;
    std::vector<uint8_t> snapshot = domain.domainSnapshot();
    uint64_t key = request.key, position = request.position;
    talos_rt_random_state_v1 nextState = state;
    if (!history.present || history.identity != identity) {
      history = CyclicHistory();
      position = 0;
    } else if (history.segment != snapshot) {
      // Retire the values the previous domain's permutation returned: its
      // prefix, or all of its values once a pass completed.
      BooleanCircuit previousCircuit;
      Bits previousBits;
      ID previousRoot;
      if (!history.rebuild(previousCircuit, previousBits, previousRoot,
                           request.width))
        return SamplerResult::Invalid;
      ModelCounter previous(previousCircuit, previousBits, &work);
      if (!previous.build(previousRoot))
        return SamplerResult::Invalid;
      uint64_t previousCardinality = previous.count().word(0);
      unsigned previousWidth = permutationWidth(previousCardinality);
      if (!previousCardinality || (position >> previousWidth) ||
          (history.complete && position))
        return SamplerResult::Invalid;
      uint64_t steps =
          history.complete ? uint64_t{1} << previousWidth : position;
      for (uint64_t step = 0; step != steps; ++step) {
        uint64_t next, rank = 0;
        if (previousWidth &&
            talos_rt_v1_random_cycle_next(key, step, previousWidth, &next,
                                          &rank) != TALOS_RT_OK)
          return SamplerResult::Invalid;
        if (rank < previousCardinality)
          history.insert(fieldValue(previous.assignment(ModelCount(rank))));
      }
      position = 0;
      history.complete = false;
    } else if (history.complete) {
      // Every legal value of the unchanged domain was returned.
      history.returned.clear();
      history.complete = false;
    }
    history.present = true;
    history.identity = identity;
    // The iteration ends when every legal value has been returned.
    if (!history.returned.empty()) {
      uint64_t returnedLegal = 0;
      std::vector<bool> bits(request.width);
      for (uint32_t value : history.returned) {
        for (unsigned bit = 0; bit != request.width; ++bit)
          bits[bit] = (value >> bit) & 1;
        returnedLegal += domain.contains(bits);
      }
      if (returnedLegal == cardinality)
        history.returned.clear();
    }
    unsigned permutation = permutationWidth(cardinality);
    if (position >> permutation)
      return SamplerResult::Invalid;
    // Continue the domain's permutation to the next value this iteration has
    // not returned. A pass that wraps without one ends the iteration.
    uint64_t value = 0;
    auto advance = [&](bool &found) {
      found = false;
      do {
        uint64_t rank = 0;
        if (permutation) {
          if (position == 0)
            key = talos_rt_v1_random_state_next64(&nextState);
          if (talos_rt_v1_random_cycle_next(key, position, permutation,
                                            &position, &rank) != TALOS_RT_OK)
            return false;
          if (rank >= cardinality)
            continue;
        }
        value = fieldValue(domain.assignment(ModelCount(rank)));
        found = !history.contains(value);
      } while (!found && position != 0);
      return true;
    };
    bool found;
    if (!advance(found))
      return SamplerResult::Invalid;
    if (!found) {
      history.returned.clear();
      if (!advance(found) || !found)
        return SamplerResult::Invalid;
    }
    history.complete = position == 0;
    size_t words = (uint64_t(width) + 63) / 64;
    std::copy_n(start, words, output);
    for (unsigned bit = 0; bit != request.width; ++bit) {
      unsigned physical = request.offset + bit;
      uint64_t mask = uint64_t{1} << (physical % 64);
      output[physical / 64] =
          (output[physical / 64] & ~mask) | (((value >> bit) & 1) ? mask : 0);
    }
    history.segment = std::move(snapshot);
    request.key = key;
    request.position = position;
    request.domain = history.write();
    state = nextState;
    return SamplerResult::Satisfiable;
  }

  SamplerResult
  weighted(unsigned width, const Bits &variable, const std::vector<ID> &bits,
           const std::vector<unsigned> &physicalBits,
           const std::vector<WeightedGroup> &groups,
           const std::vector<ID> &guards,
           const std::vector<Bits> &expressionWeights,
           const std::vector<Bits> &expressionBounds,
           const std::vector<bool> &retainedSoft, uint64_t constraintMask,
           const uint64_t *captures, const uint32_t *captureWidths,
           const std::vector<size_t> &captureOffsets, const uint64_t *start,
           const uint64_t *mutableMask, talos_rt_random_state_v1 &state,
           const uint64_t *masks, size_t layerCount, uint64_t *output) {
    std::vector<bool> active(groups.size(), false);
    for (size_t index = 0; index != groups.size(); ++index)
      active[index] =
          (groups[index].constraintBlock ==
               TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
           !((constraintMask >> groups[index].constraintBlock) & 1)) &&
          (groups[index].softPriority == UINT32_MAX ||
           (groups[index].softPriority < retainedSoft.size() &&
            retainedSoft[groups[index].softPriority]));

    // Distributions over independent inputs factor: their joint measure is
    // the product of per-component measures. Sampling each component alone
    // combines items only across distributions that share a component, not
    // across every distribution in the relation.
    InputPartition partition(circuit, bits.size());
    std::vector<ID> parts = conjuncts();
    std::vector<size_t> partInputs;
    partInputs.reserve(parts.size());
    for (ID part : parts)
      partInputs.push_back(partition.join(part));
    std::vector<size_t> groupInputs(groups.size(), InputPartition::none);
    for (size_t index = 0; index != groups.size(); ++index) {
      if (!active[index])
        continue;
      const WeightedGroup &group = groups[index];
      size_t input = InputPartition::none;
      for (size_t bit = 0; bit != bits.size(); ++bit)
        if (physicalBits[bit] >= group.targetOffset &&
            physicalBits[bit] - group.targetOffset < group.width)
          input = partition.unite(input, bit);
      if (input == InputPartition::none)
        continue;
      if (index < guards.size() && guards[index] != missing)
        input = partition.unite(input, partition.join(guards[index]));
      for (const WeightedItem &item : group.items) {
        if (item.expressionWeight)
          for (ID weightBit : expressionWeights[item.weightCapture])
            input = partition.unite(input, partition.join(weightBit));
        if (group.hasExpressionBounds)
          for (const auto &interval : item.intervals)
            if (interval.captures)
              for (uint32_t capture :
                   {interval.captures->lower, interval.captures->upper})
                for (ID bit : expressionBounds[capture])
                  input = partition.unite(input, partition.join(bit));
      }
      groupInputs[index] = input;
    }
    std::vector<size_t> components;
    for (size_t input : groupInputs)
      if (input != InputPartition::none)
        components.push_back(partition.find(input));
    std::sort(components.begin(), components.end());
    components.erase(std::unique(components.begin(), components.end()),
                     components.end());

    auto owner = [&](size_t input) {
      if (input == InputPartition::none)
        return components.size();
      size_t root = partition.find(input);
      auto found = std::lower_bound(components.begin(), components.end(), root);
      return found != components.end() && *found == root
                 ? size_t(found - components.begin())
                 : components.size();
    };
    bool remainder = false;
    for (size_t input : partInputs)
      remainder = remainder || owner(input) == components.size();

    talos_rt_random_state_v1 nextState = state;
    std::vector<bool> value;
    // Conjuncts are split before restriction; prioritized stages that fix
    // inputs never reach weighted sampling.
    if ((components.size() == 1 && !remainder) ||
        std::find(fixed.begin(), fixed.end(), true) != fixed.end()) {
      SamplerResult result = weightedComponent(
          predicate(), active, width, variable, bits, physicalBits, groups,
          guards, expressionWeights, expressionBounds, captures, captureWidths,
          captureOffsets, masks, layerCount, nextState, value);
      if (result != SamplerResult::Satisfiable)
        return result;
    } else {
      // Components holding a distribution are sampled in input order, then
      // the remaining relation, which separates further on its own.
      value.assign(bits.size(), false);
      for (size_t component = 0; component != components.size(); ++component) {
        ID relation = 1;
        for (size_t index = 0; index != parts.size(); ++index)
          if (owner(partInputs[index]) == component)
            relation = circuit.conjunction(relation, parts[index]);
        std::vector<bool> included(groups.size(), false);
        for (size_t index = 0; index != groups.size(); ++index)
          included[index] = groupInputs[index] != InputPartition::none &&
                            owner(groupInputs[index]) == component;
        std::vector<bool> sampled;
        SamplerResult result = weightedComponent(
            relation, included, width, variable, bits, physicalBits, groups,
            guards, expressionWeights, expressionBounds, captures,
            captureWidths, captureOffsets, masks, layerCount, nextState,
            sampled);
        if (result != SamplerResult::Satisfiable)
          return result;
        for (size_t bit = 0; bit != bits.size(); ++bit)
          if (owner(bit) == component)
            value[bit] = sampled[bit];
      }
      // Inputs of a distribution component are fixed in the remaining
      // relation, which never reads them, so they consume no draw there.
      Formula rest(circuit, bits, work);
      rest.physicalBits = physicalBits;
      rest.auxiliarySupport = auxiliarySupport;
      rest.setFreeFields(freeFields);
      for (size_t index = 0; index != parts.size(); ++index)
        if (owner(partInputs[index]) == components.size())
          rest.require(parts[index]);
      for (size_t bit = 0; bit != bits.size(); ++bit)
        rest.fixed[bit] = owner(bit) != components.size();
      SamplerResult result = rest.layered(width, masks, layerCount, nextState);
      if (result != SamplerResult::Satisfiable)
        return result == SamplerResult::Unsatisfiable ? SamplerResult::Invalid
                                                      : result;
      for (size_t bit = 0; bit != bits.size(); ++bit)
        if (owner(bit) == components.size())
          value[bit] = rest.fixedValues[bit];
    }
    size_t words = (uint64_t(width) + 63) / 64;
    for (size_t word = 0; word != words; ++word)
      output[word] = start[word] & ~mutableMask[word];
    for (size_t bit = 0; bit != value.size(); ++bit)
      if (value[bit] && physicalBits[bit] < width)
        output[physicalBits[bit] / 64] |= uint64_t{1}
                                          << (physicalBits[bit] % 64);
    if (width % 64)
      output[words - 1] &= (uint64_t{1} << (width % 64)) - 1;
    state = nextState;
    return SamplerResult::Satisfiable;
  }

  /// Sample the inputs of one relation under the included distributions.
  /// Inputs the relation does not read are sampled uniformly; a caller that
  /// partitions the relation keeps only its component's values.
  SamplerResult weightedComponent(
      ID predicate, const std::vector<bool> &included, unsigned width,
      const Bits &variable, const std::vector<ID> &bits,
      const std::vector<unsigned> &physicalBits,
      const std::vector<WeightedGroup> &groups, const std::vector<ID> &guards,
      const std::vector<Bits> &expressionWeights,
      const std::vector<Bits> &expressionBounds, const uint64_t *captures,
      const uint32_t *captureWidths, const std::vector<size_t> &captureOffsets,
      const uint64_t *masks, size_t layerCount,
      talos_rt_random_state_v1 &nextState, std::vector<bool> &value) {
    CircuitMark mark(circuit);
    PartDiagram part(circuit, bits, work, maxDistributionBytes);
    SamplerResult result = SamplerResult::Invalid;
    if (part.build(predicate))
      result = weightedLayers(
          part.counter, included, width, variable, bits, physicalBits, groups,
          guards, expressionWeights, expressionBounds, captures, captureWidths,
          captureOffsets, masks, layerCount, nextState, value);
    if (!part.work.exhausted())
      return result;
    work.giveUp();
    return SamplerResult::Exhausted;
  }

  /// weightedComponent() from the diagram of the relation on.
  SamplerResult weightedLayers(
      ModelCounter &counter, const std::vector<bool> &included, unsigned width,
      const Bits &variable, const std::vector<ID> &bits,
      const std::vector<unsigned> &physicalBits,
      const std::vector<WeightedGroup> &groups, const std::vector<ID> &guards,
      const std::vector<Bits> &expressionWeights,
      const std::vector<Bits> &expressionBounds, const uint64_t *captures,
      const uint32_t *captureWidths, const std::vector<size_t> &captureOffsets,
      const uint64_t *masks, size_t layerCount,
      talos_rt_random_state_v1 &nextState, std::vector<bool> &value) {
    size_t words = (uint64_t(width) + 63) / 64;
    std::vector<bool> accepted(bits.size(), false);
    std::vector<bool> acceptedValues;
    if (!expressionBounds.empty())
      acceptedValues = fixedValues;
    auto retain = [&](const std::vector<bool> &selection,
                      const std::vector<bool> &mask) {
      for (size_t bit = 0; bit < bits.size(); ++bit)
        if (mask[bit]) {
          accepted[bit] = true;
          if (!acceptedValues.empty())
            acceptedValues[bit] = selection[bit];
        }
    };
    auto readIntervalBound = [&](uint64_t capture, uint64_t &bits) {
      if (expressionBounds[capture].empty()) {
        if (captureWidths && captureWidths[capture] != 64)
          return false;
        bits = captures[captureOffsets[capture]];
        return true;
      }
      bits = 0;
      for (unsigned index = 0; index < expressionBounds[capture].size();
           ++index) {
        ID value = circuit.restrict(expressionBounds[capture][index],
                                    acceptedValues, accepted);
        if (value > 1)
          return false;
        bits |= uint64_t{value} << index;
      }
      return true;
    };
    struct Choice {
      ModelCounter region;
      ModelCount mass, count, coefficient;
    };
    struct Term {
      std::vector<size_t> choices;
      ModelCount mass;
    };
    for (size_t layer = 0; layer != std::max<size_t>(1, layerCount); ++layer) {
      std::vector<bool> keep(bits.size(), false);
      for (size_t bit = 0; bit != bits.size(); ++bit)
        keep[bit] =
            !accepted[bit] && physicalBits[bit] < width &&
            (!layerCount || ((masks[layer * words + physicalBits[bit] / 64] >>
                              (physicalBits[bit] % 64)) &
                             1));
      // An auxiliary target bit is decided with the last of its inputs.
      for (size_t bit = 0; bit != bits.size(); ++bit)
        if (physicalBits[bit] >= width)
          keep[bit] =
              !accepted[bit] &&
              std::all_of(
                  auxiliarySupport[bit].begin(), auxiliarySupport[bit].end(),
                  [&](size_t input) { return accepted[input] || keep[input]; });
      std::vector<ID> conditioningRoots;
      std::vector<bool> currentTargets(bits.size(), false);
      for (size_t index = 0; index < groups.size(); ++index) {
        if (!included[index])
          continue;
        const WeightedGroup &group = groups[index];
        bool current = false;
        for (size_t bit = 0; bit < bits.size(); ++bit)
          if (keep[bit] && physicalBits[bit] >= group.targetOffset &&
              physicalBits[bit] - group.targetOffset < group.width) {
            current = true;
            currentTargets[bit] = true;
          }
        if (!current)
          continue;
        if (guards[index] != missing && guards[index] > 1)
          conditioningRoots.push_back(guards[index]);
        for (const WeightedItem &item : group.items) {
          if (item.expressionWeight)
            for (ID weightBit : expressionWeights[item.weightCapture])
              if (weightBit > 1)
                conditioningRoots.push_back(weightBit);
          if (group.hasExpressionBounds)
            for (const auto &interval : item.intervals)
              if (interval.captures)
                for (uint32_t capture :
                     {interval.captures->lower, interval.captures->upper})
                  for (ID bit : expressionBounds[capture])
                    if (bit > 1)
                      conditioningRoots.push_back(bit);
        }
      }
      if (!conditioningRoots.empty()) {
        std::vector<bool> conditioning(bits.size(), false);
        bool needed = false;
        for (size_t input : circuitSupport(circuit, conditioningRoots))
          if (keep[input] && !currentTargets[input]) {
            conditioning[input] = true;
            needed = true;
          }
        if (needed) {
          // Sample the marginal of the unweighted companion variables from
          // the current layer's legal assignments. Then normalize each
          // item's mass given the sampled context
          // (lrm-2023.txt:34794–34809,35304–35310).
          counter.project(keep);
          ModelCount count = counter.count();
          if (count.zero())
            return SamplerResult::Invalid;
          auto sampled =
              counter.assignment(ModelCount::randomBelow(count, nextState));
          counter.restrict(sampled, conditioning);
          retain(sampled, conditioning);
          for (size_t bit = 0; bit < bits.size(); ++bit)
            keep[bit] = keep[bit] && !conditioning[bit];
        }
      }
      std::vector<bool> targets(bits.size(), false);
      std::vector<std::vector<Choice>> choices;
      for (size_t groupIndex = 0; groupIndex != groups.size(); ++groupIndex) {
        if (!included[groupIndex])
          continue;
        const WeightedGroup &originalGroup = groups[groupIndex];
        std::vector<bool> target(bits.size(), false);
        bool current = false, later = false;
        for (size_t bit = 0; bit != bits.size(); ++bit) {
          target[bit] = !accepted[bit] &&
                        physicalBits[bit] >= originalGroup.targetOffset &&
                        physicalBits[bit] - originalGroup.targetOffset <
                            originalGroup.width;
          current |= target[bit] && keep[bit];
          later |= target[bit] && !keep[bit];
        }
        if (!current)
          continue;
        // The compiler requires each distributed target to belong to one
        // solve layer. Partially ordered target paths need a posterior measure
        // carried across their layers rather than fresh range normalization.
        if (later)
          return SamplerResult::Invalid;
        ID guard = groupIndex < guards.size() && guards[groupIndex] != missing
                       ? guards[groupIndex]
                       : 1;
        if (!counter.mayCopy(/*copies=*/2))
          return SamplerResult::Exhausted;
        ModelCounter active = counter;
        ModelCounter inactive = counter;
        if (!active.constrain(guard) || !inactive.constrain(guard ^ 1))
          return SamplerResult::Invalid;
        if (active.count().zero())
          continue;
        // Activation is state or an already accepted ordering layer. A guard
        // that still varies needs a conditional, scale-invariant measure.
        if (!inactive.count().zero())
          return SamplerResult::Invalid;
        std::optional<WeightedGroup> resolved;
        if (originalGroup.hasExpressionBounds) {
          resolved = originalGroup;
          if (!resolveWeightedIntervals(*resolved, readIntervalBound))
            return SamplerResult::Invalid;
        }
        const WeightedGroup &group = resolved ? *resolved : originalGroup;
        std::vector<Choice> eligible;
        ModelCount denominator(1);
        Bits field(variable.begin() + group.targetOffset,
                   variable.begin() + group.targetOffset + group.width);
        if (group.isSigned)
          field.back() ^= 1;
        for (const WeightedItem &item : group.items) {
          unsigned weightWidth =
              captureWidths ? captureWidths[item.weightCapture] : 64;
          size_t weightWords = (uint64_t(weightWidth) + 63) / 64;
          ModelCount mass;
          if (!item.expressionWeight) {
            std::vector<uint64_t> weight(
                captures + captureOffsets[item.weightCapture],
                captures + captureOffsets[item.weightCapture] + weightWords);
            if (weightWidth % 64)
              weight.back() &= (uint64_t{1} << (weightWidth % 64)) - 1;
            mass = ModelCount::fromWords(weight.data(), weight.size());
          }
          if ((!item.expressionWeight && mass.zero()) || item.intervals.empty())
            continue;
          ID region = 0;
          for (const WeightedInterval &interval : item.intervals) {
            ID match = 1;
            if (interval.cardinality != 0) {
              match = circuit.conjunction(
                  atLeast(field, interval.lower),
                  atMost(field, interval.lower + interval.cardinality - 1));
            }
            region = circuit.disjunction(region, match);
          }
          if (!counter.mayCopy())
            return SamplerResult::Exhausted;
          ModelCounter range = counter;
          if (!range.constrain(region))
            return SamplerResult::Invalid;
          range.project(target);
          ModelCount count = range.count();
          if (count.zero())
            continue;
          denominator = denominator.multiplied(count);
          auto originalMass = [&](ModelCount value) {
            if (!item.perRange) {
              uint64_t cardinality = item.intervals.front().cardinality;
              value =
                  value.multiplied(cardinality ? ModelCount(cardinality)
                                               : ModelCount::powerOfTwo(64));
            }
            return value;
          };
          if (item.expressionWeight) {
            const Bits &weight = expressionWeights[item.weightCapture];
            if (weight.size() != weightWidth)
              return SamplerResult::Invalid;
            // An unsigned expression is the sum of its set-bit masses.
            // Every bit uses the original item's legal-value denominator,
            // including values where that particular bit is zero.
            for (unsigned bit = 0; bit != weightWidth; ++bit) {
              if (weight[bit] == 0)
                continue;
              if (!counter.mayCopy(/*copies=*/2))
                return SamplerResult::Exhausted;
              ModelCounter weightedRange = counter;
              if (!weightedRange.constrain(
                      circuit.conjunction(region, weight[bit])))
                return SamplerResult::Invalid;
              weightedRange.project(target);
              if (weightedRange.count().zero())
                continue;
              // Each weight bit must be determined by this target and the
              // accepted prefix. Reject unresolved companion-dependent roots
              // rather than assigning their existential projection a mass.
              ModelCounter zeroRange = counter;
              if (!zeroRange.constrain(
                      circuit.conjunction(region, weight[bit] ^ 1)))
                return SamplerResult::Invalid;
              zeroRange.project(target);
              ModelCount covered = weightedRange.count();
              covered.add(zeroRange.count());
              // Both projections cover the original range. Their counts add
              // to its count exactly when their target values are disjoint.
              if (covered.compare(count) != 0)
                return SamplerResult::Invalid;
              if (!weightedRange.spendCopy())
                return SamplerResult::Exhausted;
              eligible.push_back({std::move(weightedRange),
                                  originalMass(ModelCount::powerOfTwo(bit)),
                                  count, ModelCount()});
            }
          } else {
            if (!range.spendCopy())
              return SamplerResult::Exhausted;
            eligible.push_back({std::move(range), originalMass(std::move(mass)),
                                count, ModelCount()});
          }
        }
        if (eligible.empty())
          return SamplerResult::Invalid;
        // Each source item's original mass is shared by its legal target
        // values. A common denominator keeps the resulting ratios integral
        // without a fixed-width normalization or rounding step.
        for (Choice &choice : eligible)
          choice.coefficient =
              choice.mass.multiplied(denominator.divided(choice.count));
        choices.push_back(std::move(eligible));
        for (size_t bit = 0; bit != bits.size(); ++bit)
          targets[bit] = targets[bit] || target[bit];
      }
      if (!choices.empty()) {
        // Coupled distributions combine their items. Exact weights need every
        // combination's legal count, so bound that work and report it rather
        // than spinning inside randomize().
        size_t combinations = 1;
        for (const std::vector<Choice> &group : choices) {
          if (combinations > maxDistributionTerms / group.size())
            return SamplerResult::Exhausted;
          combinations *= group.size();
        }
        std::vector<size_t> indices(choices.size(), 0);
        std::vector<Term> terms;
        ModelCount total;
        for (;;) {
          if (!counter.mayCopy())
            return SamplerResult::Exhausted;
          ModelCounter branch = counter;
          ModelCount coefficient(1);
          for (size_t group = 0; group != choices.size(); ++group) {
            const Choice &choice = choices[group][indices[group]];
            if (!branch.intersect(choice.region))
              return SamplerResult::Invalid;
            coefficient = coefficient.multiplied(choice.coefficient);
          }
          branch.project(targets);
          ModelCount mass = coefficient.multiplied(branch.count());
          if (!mass.zero()) {
            total.add(mass);
            terms.push_back({indices, std::move(mass)});
          }
          size_t index = indices.size();
          while (index != 0) {
            --index;
            if (++indices[index] != choices[index].size())
              break;
            indices[index] = 0;
          }
          if (index == 0 && indices.front() == 0)
            break;
        }
        if (total.zero())
          return SamplerResult::Invalid;
        ModelCount rank = ModelCount::randomBelow(total, nextState);
        const Term *selected = nullptr;
        for (const Term &term : terms) {
          if (rank.compare(term.mass) < 0) {
            selected = &term;
            break;
          }
          rank.subtract(term.mass);
        }
        if (!selected)
          return SamplerResult::Invalid;
        if (!counter.mayCopy())
          return SamplerResult::Exhausted;
        ModelCounter branch = counter;
        for (size_t group = 0; group != choices.size(); ++group)
          if (!branch.intersect(
                  choices[group][selected->choices[group]].region))
            return SamplerResult::Invalid;
        branch.project(targets);
        auto selection = branch.assignment(
            ModelCount::randomBelow(branch.count(), nextState));
        counter.restrict(selection, targets);
        retain(selection, targets);
      }
      counter.project(keep);
      ModelCount count = counter.count();
      if (count.zero())
        return SamplerResult::Invalid;
      auto chosen =
          counter.assignment(ModelCount::randomBelow(count, nextState));
      counter.restrict(chosen, keep);
      retain(chosen, keep);
    }
    counter.project(std::vector<bool>(bits.size(), true));
    ModelCount count = counter.count();
    if (count.zero())
      return SamplerResult::Invalid;
    value = counter.assignment(ModelCount::randomBelow(count, nextState));
    return SamplerResult::Satisfiable;
  }

  /// The first layer's projection is empty exactly when the relation is, so
  /// an unsatisfiable relation is reported without a separate check.
  SamplerResult ordered(unsigned width, const uint64_t *start,
                        const uint64_t *mutableMask,
                        talos_rt_random_state_v1 &state, const uint64_t *masks,
                        size_t layerCount, uint64_t *output) {
    // The unspecified remaining fields retain the ordinary joint distribution
    // conditional on the accepted earlier-layer values.
    talos_rt_random_state_v1 nextState = state;
    SamplerResult status = layered(width, masks, layerCount, nextState);
    if (status != SamplerResult::Satisfiable)
      return status;
    size_t words = (uint64_t(width) + 63) / 64;
    for (size_t index = 0; index != words; ++index)
      output[index] = start[index] & ~mutableMask[index];
    for (size_t bit = 0; bit != bits.size(); ++bit)
      if (fixedValues[bit])
        output[physicalBits[bit] / 64] |= uint64_t{1}
                                          << (physicalBits[bit] % 64);
    if (width % 64)
      output[words - 1] &= (uint64_t{1} << (width % 64)) - 1;
    state = nextState;
    return SamplerResult::Satisfiable;
  }

  bool projection(const OrderMask &mask, talos_rt_random_state_v1 &state,
                  OrderMask &output) {
    std::vector<bool> keep(bits.size(), false);
    for (size_t bit = 0; bit != bits.size(); ++bit)
      keep[bit] =
          !fixed[bit] &&
          ((mask[physicalBits[bit] / 64] >> (physicalBits[bit] % 64)) & 1);
    // Each stage checks its relation before choosing its layers.
    if (choose(keep, state, true) != SamplerResult::Satisfiable)
      return false;
    for (size_t index = 0; index != bits.size(); ++index) {
      if (!keep[index])
        continue;
      unsigned bit = physicalBits[index];
      uint64_t field = uint64_t{1} << (bit % 64);
      output[bit / 64] =
          (output[bit / 64] & ~field) | (fixedValues[index] ? field : 0);
    }
    return true;
  }

  // IEEE 1800-2023 18.5.11. Keep the order of actual arguments and
  // results. Within a packed variable, draw the bits connected to an
  // argument by live constraints on this stage and already fixed values.
  // Independent fields and constraints needing a later variable stay late.
  static void
  widenPackedStages(std::vector<OrderMask> &stages, const OrderMask &arguments,
                    const std::vector<PackedArgumentRange> &ranges,
                    OrderMask &unordered, OrderMask &later,
                    const std::vector<const PriorityInput *> &hard,
                    const std::vector<const PriorityInput *> &soft) {
    for (size_t i = 0; i + 1 < stages.size(); ++i) {
      auto &stage = stages[i];
      OrderMask eligible(stage.size()), connected(stage.size());
      for (size_t w = 0; w < stage.size(); ++w) {
        later[w] &= ~stage[w];
        connected[w] = stage[w] & arguments[w];
      }
      for (auto [first, width] : ranges) {
        auto selected = [&](unsigned bit) {
          return (connected[bit / 64] >> (bit % 64)) & 1;
        };
        unsigned end = first + width;
        unsigned bit = first;
        while (bit < end && !selected(bit))
          ++bit;
        if (bit != end)
          for (bit = first; bit < end; ++bit)
            eligible[bit / 64] |= uint64_t{1} << (bit % 64);
      }
      for (size_t w = 0; w < stage.size(); ++w)
        eligible[w] &= unordered[w];
      // A newly reached bit can activate an earlier row, including one
      // without a guard. Only live rows participate (18.5.12, 18.9).
      bool changed;
      do {
        changed = false;
        for (const auto *rows : {&hard, &soft})
          for (const auto *row : *rows) {
            if (!row || !orderIntersects(row->references, connected))
              continue;
            // Only an argument still to be drawn delays its row. Inactive
            // variables and earlier stages are state (18.8, 18.5.11).
            bool ready = true;
            for (size_t w = 0; w < stage.size(); ++w)
              if ((row->arguments[w] & (stage[w] | later[w])) ||
                  (row->references[w] & later[w] & ~eligible[w])) {
                ready = false;
                break;
              }
            if (!ready)
              continue;
            for (size_t w = 0; w < stage.size(); ++w) {
              uint64_t more = row->references[w] & eligible[w] & ~connected[w];
              changed |= more != 0;
              connected[w] |= more;
            }
          }
      } while (changed);
      for (size_t w = 0; w < stage.size(); ++w) {
        stage[w] |= connected[w];
        later[w] &= ~connected[w];
        stages.back()[w] &= ~connected[w];
        unordered[w] &= ~connected[w];
      }
    }
  }

  SamplerResult
  prioritized(const Bits &bits, const std::vector<unsigned> &physicalBits,
              const std::vector<ID> &hard, const std::vector<ID> &soft,
              const std::vector<const PriorityInput *> &hardInputs,
              const std::vector<const PriorityInput *> &softInputs,
              const std::vector<ID> &domains,
              const std::vector<PackedArgumentRange> &ranges,
              const std::vector<SolveOrderEdge> &edges, const uint64_t *start,
              const uint64_t *mutableMask, size_t wordCount,
              uint64_t disabledBlocks, talos_rt_random_state_v1 &state,
              uint64_t *output, FunctionStageSampleRequest *yieldStage) {
    OrderMask arguments(wordCount, 0);
    for (const PriorityInput *input : hardInputs)
      if (input)
        orderUnite(arguments, input->arguments);
    for (const PriorityInput *input : softInputs)
      if (input)
        orderUnite(arguments, input->arguments);
    std::vector<OrderMask> stages;
    OrderMask pending(mutableMask, mutableMask + wordCount), unordered;
    if (!buildSolveOrderLayers(edges, pending, disabledBlocks, true, stages,
                               false, &arguments,
                               ranges.empty() ? nullptr : &unordered))
      return SamplerResult::OrderCycle;
    if (!ranges.empty() && stages.size() > 1)
      widenPackedStages(stages, arguments, ranges, unordered, pending,
                        hardInputs, softInputs);
    std::vector<size_t> inputStages(bits.size(), 0);
    for (size_t bit = 0; bit != bits.size(); ++bit)
      for (size_t stage = 0; stage != stages.size(); ++stage)
        if ((stages[stage][physicalBits[bit] / 64] >>
             (physicalBits[bit] % 64)) &
            1)
          inputStages[bit] = stage;
    auto stageFor = [&](ID predicate, const PriorityInput *input,
                        size_t &stage) {
      stage = 0;
      if (input) {
        for (size_t bit = 0; bit != bits.size(); ++bit) {
          unsigned physical = physicalBits[bit];
          if ((input->references[physical / 64] >> (physical % 64)) & 1)
            stage = std::max(stage, inputStages[bit]);
          if ((input->arguments[physical / 64] >> (physical % 64)) & 1)
            stage = std::max(stage, inputStages[bit] + 1);
        }
      } else {
        std::unordered_set<ID> visited;
        std::vector<ID> pending{predicate};
        while (!pending.empty()) {
          ID id = pending.back() / 2;
          pending.pop_back();
          if (!visited.insert(id).second || !id)
            continue;
          const auto &node = circuit.getNodes()[id];
          if (node.opcode == PlanOpcode::RandomBit)
            stage = std::max(stage, inputStages[node.b]);
          else {
            pending.push_back(node.a);
            pending.push_back(node.b);
          }
        }
      }
      return stage < stages.size();
    };
    std::vector<size_t> hardStages(hard.size()), softStages(soft.size());
    for (size_t index = 0; index != hard.size(); ++index)
      if (!stageFor(hard[index], hardInputs[index], hardStages[index]))
        return SamplerResult::Unavailable;
    for (size_t index = 0; index != soft.size(); ++index)
      if (soft[index] != missing &&
          !stageFor(soft[index], softInputs[index], softStages[index]))
        return SamplerResult::Unavailable;
    talos_rt_random_state_v1 nextState = state;
    OrderMask assignment(start, start + wordCount);
    for (size_t stage = 0; stage != stages.size(); ++stage) {
      requirements.clear();
      checkpoints.clear();
      for (ID domain : domains)
        require(domain);
      for (size_t index = 0; index != hard.size(); ++index)
        if (hardStages[index] == stage)
          require(hard[index]);
      auto status = check();
      if (status != SamplerResult::Satisfiable) {
        // Earlier priority stages already consumed draws to choose their
        // variables (IEEE 1800-2023 18.5.11). Advance the RNG past those draws
        // on unsatisfiability so the next randomize() call is independent and
        // cannot replay rejected draws, while still leaving assignments untouched.
        if (status == SamplerResult::Unsatisfiable && !work.exhausted())
          state = nextState;
        return status;
      }
      for (size_t priority = soft.size(); priority-- != 0;) {
        if (soft[priority] == missing || softStages[priority] != stage)
          continue;
        push();
        require(soft[priority]);
        status = check();
        if (status != SamplerResult::Satisfiable &&
            status != SamplerResult::Unsatisfiable)
          return status;
        if (status == SamplerResult::Unsatisfiable)
          pop();
      }
      std::vector<OrderMask> layers;
      if (!buildSolveOrderLayers(edges, stages[stage], disabledBlocks, false,
                                 layers, true))
        return SamplerResult::OrderCycle;
      if (layers.empty())
        layers.push_back(stages[stage]);
      for (const OrderMask &layer : layers)
        if (!projection(layer, nextState, assignment))
          return SamplerResult::Invalid;
      for (size_t bit = 0; bit != bits.size(); ++bit)
        if ((stages[stage][physicalBits[bit] / 64] >>
             (physicalBits[bit] % 64)) &
            1) {
          fixed[bit] = true;
          fixedValues[bit] =
              (assignment[physicalBits[bit] / 64] >> (physicalBits[bit] % 64)) &
              1;
        }
      if (yieldStage) {
        OrderMask remaining(mutableMask, mutableMask + wordCount);
        for (size_t word = 0; word != wordCount; ++word)
          remaining[word] &= ~stages[stage][word];
        // Allocate the continuation before publishing any part of this
        // tentative sample. The final swap and scalar copies cannot throw.
        yieldStage->remainingMask.swap(remaining);
        yieldStage->complete = stage + 1 == stages.size();
        std::copy(assignment.begin(), assignment.end(), output);
        state = nextState;
        return SamplerResult::Satisfiable;
      }
    }
    std::copy(assignment.begin(), assignment.end(), output);
    state = nextState;
    return SamplerResult::Satisfiable;
  }

  BooleanCircuit &circuit;
  const Bits &bits;
  SolverWork &work;
  std::vector<unsigned> physicalBits;
  // Inputs that an auxiliary expression-target bit is defined over; empty for
  // assignment bits.
  std::vector<std::vector<size_t>> auxiliarySupport;
  std::vector<bool> fixed, fixedValues;
  std::vector<ID> requirements;
  std::vector<size_t> checkpoints;
  NodeScratch scratch;
  std::vector<FreeField> freeFields;
  random::FlatMap<ID, size_t> freeFieldIndex;
  std::vector<size_t> ordinals;
  UniformSelection *prepared = nullptr;
};

// An inside comparison uses wildcard equality on integral members
// (11.4.13, lrm-2023.txt:18616–18625). The captured sequence is state for
// this solve, so its patterns specialize the exact candidate relation.
std::optional<ID> bindSequenceQuery(BooleanCircuit &circuit,
                                    const random::SequenceQuery &query,
                                    talos_rt_context *context,
                                    const Bits &variable, uint64_t handle) {
  if (!handle)
    return ID{0};
  auto *object = talos_rt_object_from_managed_word(handle);
  if (!talos_rt_managed_object_belongs_to(context, object))
    return std::nullopt;
  uint64_t count = talos_rt_v1_container_size(object);
  if (count > INT64_MAX)
    return std::nullopt;
  size_t words = (uint64_t(query.elementWidth) + 63) / 64;
  std::vector<uint64_t> data(words), unknown(query.fourState ? words : 0);
  unsigned width = std::max(query.width, query.elementWidth);
  ID result = 0;
  for (uint64_t index = 0; index < count; ++index) {
    if (talos_rt_v1_container_read_checked(
            object, static_cast<int64_t>(index), data.data(),
            words * sizeof(uint64_t),
            query.fourState ? unknown.data() : nullptr,
            unknown.size() * sizeof(uint64_t)) != TALOS_RT_OK)
      return std::nullopt;
    ID pattern = 1;
    for (unsigned bit = 0; bit < width; ++bit) {
      unsigned fieldBit = std::min(bit, query.width - 1);
      ID candidate = bit < query.width || query.signExtend
                         ? variable[query.firstBit + fieldBit]
                         : 0;
      unsigned elementBit = std::min(bit, query.elementWidth - 1);
      bool readBit = bit < query.elementWidth || query.signExtend;
      uint64_t mask = uint64_t{1} << (elementBit % 64);
      if (readBit && query.fourState && (unknown[elementBit / 64] & mask))
        continue;
      bool expected = readBit && (data[elementBit / 64] & mask);
      pattern = circuit.conjunction(pattern, candidate ^ (expected ? 0 : 1));
    }
    result = circuit.disjunction(result, pattern);
  }
  return result;
}

/// A foreach constraint applies its body to each element (IEEE 1800-2023
/// 18.5.7.1), and membership in an array compares with each element (11.4.13).
/// The generated code wrote the state that such a body reads for each element
/// into a row of a queue, so the plan of the body is specialized once for each
/// row.
class RowBinder {
public:
  RowBinder(BooleanCircuit &circuit, const random::SamplerPlanView &plan,
            const uint8_t *instructions, unsigned instructionCount,
            unsigned captureCount, talos_rt_context *context,
            std::function<uint64_t(unsigned)> capture,
            std::vector<ID> &specialized)
      : circuit(circuit), plan(plan), instructions(instructions),
        instructionCount(instructionCount), captureCount(captureCount),
        context(context), capture(std::move(capture)), specialized(specialized),
        bodyOf(plan.nodeCount) {}

  bool read() { return nesting.read(instructions, instructionCount); }

  /// Specializes a node, or keeps one that depends on a row for each row.
  bool visit(uint32_t index, PlanOpcode opcode, uint32_t a, uint32_t b) {
    uint32_t body = 0;
    if (opcode == PlanOpcode::RowBit)
      body = a + 1;
    else if (opcode == PlanOpcode::ForEach)
      body = nesting.of(b);
    else
      body = nesting.inner(bodyOf[a / 2], bodyOf[b / 2]).value_or(0);
    bodyOf[index] = body;
    if (!body)
      return specialize(index, opcode, a, b);
    bodies[body].nodes.push_back(index);
    return true;
  }

  /// Calls `each` with every row of an outermost body and the value of the plan
  /// handle for that row, until it returns false.
  bool
  rows(uint32_t begin, uint32_t handle,
       const std::function<bool(const std::vector<uint64_t> &, ID)> &each) {
    return rows(begin, handle, nullptr, each);
  }

  uint32_t enclosing(uint32_t instruction) const {
    return nesting.of(instruction);
  }

private:
  struct Body {
    // The plan nodes that depend on the row of the body and not on one of a
    // body inside it.
    std::vector<uint32_t> nodes;
    std::vector<uint64_t> row;
  };

  ID value(uint32_t handle) const {
    return specialized[handle / 2] ^ (handle & 1);
  }

  bool specialize(uint32_t index, PlanOpcode opcode, uint32_t a, uint32_t b) {
    if (opcode == PlanOpcode::RowBit) {
      specialized[index] = (bodies[a + 1].row[b / 64] >> (b % 64)) & 1;
      return true;
    }
    if (opcode == PlanOpcode::And) {
      specialized[index] = circuit.conjunction(value(a), value(b));
      return true;
    }
    uint32_t outer = nesting.of(b);
    std::vector<ID> results;
    bool contradiction = false;
    if (!rows(b, a, outer ? &bodies[outer].row : nullptr,
              [&](const std::vector<uint64_t> &, ID result) {
                contradiction = result == 0;
                if (result != 1)
                  results.push_back(result);
                return !contradiction;
              }))
      return false;
    if (contradiction) {
      specialized[index] = 0;
      return true;
    }
    // Keep the conjunction shallow for many rows.
    while (results.size() > 1) {
      size_t kept = 0;
      for (size_t left = 0; left < results.size(); left += 2)
        results[kept++] =
            left + 1 == results.size()
                ? results[left]
                : circuit.conjunction(results[left], results[left + 1]);
      results.resize(kept);
    }
    specialized[index] = results.empty() ? ID{1} : results.front();
    return true;
  }

  bool
  rows(uint32_t begin, uint32_t handle, const std::vector<uint64_t> *outer,
       const std::function<bool(const std::vector<uint64_t> &, ID)> &each) {
    auto loop = random::readRowLoop(instructions, begin, instructionCount,
                                    captureCount);
    if (!loop || !context)
      return false;
    uint64_t word = capture(loop->capture);
    auto *object = talos_rt_object_from_managed_word(word);
    if (!word || !talos_rt_managed_object_belongs_to(context, object))
      return false;
    uint64_t first = 0, last = talos_rt_v1_container_size(object);
    if (last > INT64_MAX)
      return false;
    if (outer) {
      if ((*outer)[loop->range] > (*outer)[loop->range + 1] ||
          (*outer)[loop->range + 1] > last)
        return false;
      first = (*outer)[loop->range];
      last = (*outer)[loop->range + 1];
    }
    if ((last - first) % loop->words)
      return false;
    Body &body = bodies[begin + 1];
    body.row.resize(loop->words);
    for (uint64_t start = first; start != last; start += loop->words) {
      for (unsigned offset = 0; offset != loop->words; ++offset)
        if (talos_rt_v1_container_read_checked(
                object, static_cast<int64_t>(start + offset), &body.row[offset],
                sizeof(uint64_t), nullptr, 0) != TALOS_RT_OK)
          return false;
      for (uint32_t index : body.nodes) {
        const uint8_t *p =
            plan.nodes + size_t(index) * random::samplerPlanNodeSize;
        if (!specialize(index, static_cast<PlanOpcode>(read32(p)),
                        read32(p + 4), read32(p + 8)))
          return false;
      }
      if (!each(body.row, value(handle)))
        break;
    }
    return true;
  }

  BooleanCircuit &circuit;
  const random::SamplerPlanView &plan;
  const uint8_t *instructions;
  unsigned instructionCount, captureCount;
  talos_rt_context *context;
  std::function<uint64_t(unsigned)> capture;
  std::vector<ID> &specialized;
  random::RowLoopNesting nesting;
  // One plus the innermost FOREACH_BEGIN whose row a node depends on, or zero.
  std::vector<uint32_t> bodyOf;
  std::unordered_map<uint32_t, Body> bodies;
};

} // namespace

static SamplerResult
samplePlan(const uint8_t *program, size_t programSize, const uint64_t *start,
           const uint64_t *mutableMask, size_t assignmentWords,
           uint64_t constraintMask, const uint64_t *captures,
           const uint32_t *captureWidths, size_t captureCount,
           uint64_t *assignment, talos_rt_random_state_v1 *randomState,
           const uint64_t *orderedMasks, size_t orderedLayerCount,
           CyclicSampleRequest *cyclic,
           const random::SamplerPlanView *validatedPlan,
           FunctionStageSampleRequest *functionStage, talos_rt_context *context,
           SolverWork &work) {
  if (programSize < TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE ||
      read32(program + 16) != captureCount ||
      !(read32(program + 20) & TALOS_RT_RANDOM_PROGRAM_HAS_SAMPLER_PLAN))
    return SamplerResult::Unavailable;
  random::SamplerPlanView plan;
  if (validatedPlan)
    plan = *validatedPlan;
  else if (!random::readSamplerPlan(program, programSize, captureWidths, plan))
    return SamplerResult::Invalid;
  size_t fullProgramSize = programSize;
  programSize = plan.coreSize;
  bool wide = read16(program + 4) == TALOS_RT_RANDOM_PROGRAM_VERSION_V2;
  unsigned header = wide ? TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE_V2
                         : TALOS_RT_RANDOM_PROGRAM_HEADER_SIZE;
  unsigned width = read32(program + 8), instructions = read32(program + 12);
  unsigned flags = read32(program + 20);
  bool uniform = (flags & TALOS_RT_RANDOM_PROGRAM_EXACT_UNIFORM) != 0;
  bool weighted = (flags & TALOS_RT_RANDOM_PROGRAM_EXACT_WEIGHTED) != 0;
  bool exact = uniform || weighted;
  bool functionPriority =
      (flags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_PRIORITY) != 0;
  bool dynamicMasks =
      (flags & TALOS_RT_RANDOM_PROGRAM_HAS_GUARD_INPUT_MASKS) != 0;
  bool origins =
      (flags & TALOS_RT_RANDOM_PROGRAM_HAS_FUNCTION_EDGE_ORIGINS) != 0;
  if (origins && !functionPriority)
    return SamplerResult::Invalid;
  if (functionStage && (!functionPriority || cyclic))
    return SamplerResult::Unavailable;
  if (assignmentWords != std::max<uint64_t>(1, (uint64_t(width) + 63) / 64) ||
      ((flags & TALOS_RT_RANDOM_PROGRAM_HAS_DIST) && !weighted) ||
      (weighted &&
       (!(flags & TALOS_RT_RANDOM_PROGRAM_HAS_DIST) || functionPriority)) ||
      !exact || !randomState || (orderedLayerCount && !orderedMasks))
    return SamplerResult::Unavailable;
  thread_local UniformSelectionCache uniformCache;
  std::optional<UniformSelection> prepared;
  if (uniform && !weighted && !functionPriority && !cyclic &&
      !orderedLayerCount &&
      !(flags & (TALOS_RT_RANDOM_PROGRAM_HAS_DIST |
                 TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES))) {
    auto bindings =
        uniformBindings(fullProgramSize, start, mutableMask, assignmentWords,
                        constraintMask, captures, captureWidths, captureCount);
    if (bindings) {
      if (const auto *selection =
              uniformCache.find(program, fullProgramSize, *bindings)) {
        selection->sample(start, mutableMask, assignmentWords, width,
                          *randomState, assignment);
        return SamplerResult::Satisfiable;
      }
      if (uniformCache.repeated(program, fullProgramSize, *bindings))
        prepared.emplace(
            UniformSelection{std::move(*bindings), {}, fullProgramSize});
    }
  }
  std::vector<size_t> captureOffsets(captureCount);
  for (size_t capture = 1; capture < captureCount; ++capture)
    captureOffsets[capture] =
        captureOffsets[capture - 1] +
        (captureWidths ? (uint64_t(captureWidths[capture - 1]) + 63) / 64 : 1);

  // The compiler chooses the variable order once. Binding modes may remove
  // inputs, but preserves that order for every conditional projection.
  std::vector<unsigned> orderedBits(width);
  for (unsigned index = 1; index != plan.nodeCount; ++index) {
    const uint8_t *p = plan.nodes + size_t(index) * random::samplerPlanNodeSize;
    if (static_cast<PlanOpcode>(read32(p)) == PlanOpcode::RandomBit)
      orderedBits[read32(p + 8)] = read32(p + 4);
  }
  BooleanCircuit circuit;
  // Specialization creates about one gate per plan node.
  circuit.reserve(plan.nodeCount);
  Bits variable(width), booleanBits;
  std::vector<unsigned> physicalBits;
  for (unsigned physical : orderedBits) {
    if ((mutableMask[physical / 64] >> (physical % 64)) & 1) {
      variable[physical] =
          circuit.input(PlanOpcode::RandomBit, physical, booleanBits.size());
      booleanBits.push_back(variable[physical]);
      physicalBits.push_back(physical);
    } else
      variable[physical] = (start[physical / 64] >> (physical % 64)) & 1;
  }
  std::vector<ID> specialized(plan.nodeCount);
  struct RealCell {
    std::array<uint64_t, TALOS_RT_REAL64_RANK_WORDS> first{}, last{};
  };
  std::unordered_map<uint64_t, RealCell> realCells;
  auto handle = [&](uint32_t id) { return specialized[id / 2] ^ (id & 1); };
  std::optional<RowBinder> rows;
  if (flags & TALOS_RT_RANDOM_PROGRAM_HAS_SEQUENCE_QUERIES) {
    rows.emplace(
        circuit, plan, program + header, instructions, captureCount, context,
        [&](unsigned index) { return captures[captureOffsets[index]]; },
        specialized);
    if (!rows->read())
      return SamplerResult::Invalid;
  }
  for (unsigned index = 1; index != plan.nodeCount; ++index) {
    const uint8_t *p = plan.nodes + size_t(index) * random::samplerPlanNodeSize;
    unsigned a = read32(p + 4), b = read32(p + 8);
    switch (static_cast<PlanOpcode>(read32(p))) {
    case PlanOpcode::RandomBit:
      specialized[index] = variable[a];
      break;
    case PlanOpcode::CaptureBit:
      specialized[index] =
          (captures[captureOffsets[a] + b / 64] >> (b % 64)) & 1;
      break;
    case PlanOpcode::InsideSequence: {
      auto query = random::readSequenceQuery(program + header, a, instructions,
                                             width, captureCount);
      if (!query || !context)
        return SamplerResult::Invalid;
      auto result = bindSequenceQuery(circuit, *query, context, variable,
                                      captures[captureOffsets[query->capture]]);
      if (!result)
        return SamplerResult::Invalid;
      specialized[index] = *result;
      break;
    }
    case PlanOpcode::RowBit:
    case PlanOpcode::ForEach:
      if (!rows ||
          !rows->visit(index, static_cast<PlanOpcode>(read32(p)), a, b))
        return SamplerResult::Invalid;
      break;
    case PlanOpcode::ConstraintEnabled:
      specialized[index] = ((constraintMask >> a) & 1) == 0;
      break;
    case PlanOpcode::Real32FirstBit:
    case PlanOpcode::Real32LastBit:
    case PlanOpcode::Real64FirstBit:
    case PlanOpcode::Real64LastBit:
    case PlanOpcode::Real32From64FirstBit:
    case PlanOpcode::Real32From64LastBit: {
      unsigned precision =
          random::realCellPrecision(static_cast<PlanOpcode>(read32(p)));
      bool narrowed =
          random::realCellNarrowed(static_cast<PlanOpcode>(read32(p)));
      uint64_t key = (uint64_t(a) << 2) | (narrowed ? 2 : precision == 64);
      auto [entry, inserted] = realCells.try_emplace(key);
      if (inserted) {
        uint64_t payload = captures[captureOffsets[a]];
        if (precision == 32) {
          uint32_t word = narrowed ? narrowReal64Payload(payload)
                                   : static_cast<uint32_t>(payload);
          float value;
          std::memcpy(&value, &word, sizeof(value));
          RealCoordinates<float>::cell(value, entry->second.first.data(),
                                       entry->second.last.data());
        } else {
          double value;
          std::memcpy(&value, &payload, sizeof(value));
          RealCoordinates<double>::cell(value, entry->second.first.data(),
                                        entry->second.last.data());
        }
      }
      bool first =
          static_cast<PlanOpcode>(read32(p)) == PlanOpcode::Real32FirstBit ||
          static_cast<PlanOpcode>(read32(p)) ==
              PlanOpcode::Real32From64FirstBit ||
          static_cast<PlanOpcode>(read32(p)) == PlanOpcode::Real64FirstBit;
      const auto &words = first ? entry->second.first : entry->second.last;
      specialized[index] = (words[b / 64] >> (b % 64)) & 1;
      break;
    }
    case PlanOpcode::And:
      if (!rows)
        specialized[index] = circuit.conjunction(handle(a), handle(b));
      else if (!rows->visit(index, PlanOpcode::And, a, b))
        return SamplerResult::Invalid;
      break;
    default:
      return SamplerResult::Invalid;
    }
  }
  std::vector<ID> roots(instructions, missing);
  // Soft constraints of rows, with their places among all soft constraints.
  struct Preference {
    std::vector<uint64_t> place;
    ID predicate;
    bool ofRow;
  };
  std::vector<Preference> preferences;
  for (unsigned index = 0; index != plan.rootCount; ++index) {
    const uint8_t *p = plan.roots + size_t(index) * random::samplerPlanRootSize;
    uint32_t instruction = read32(p), root = read32(p + 4);
    const uint8_t *end = program + header + size_t(instruction) * 16;
    if (end[0] != TALOS_RT_RANDOM_END_SOFT_ROWS_V2) {
      roots[instruction] = handle(root);
      continue;
    }
    uint32_t block = read32(end + 8), places = read32(end + 4);
    if (!rows || functionPriority)
      return SamplerResult::Invalid;
    if (block != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 &&
        (constraintMask & (uint64_t{1} << block)))
      continue;
    if (!rows->rows(
            rows->enclosing(instruction) - 1, root,
            [&](const std::vector<uint64_t> &row, ID predicate) {
              // A preference that always holds or never does decides
              // nothing.
              if (predicate > 1)
                preferences.push_back(
                    {{row.begin(), row.begin() + places}, predicate, true});
              return true;
            }))
      return SamplerResult::Invalid;
  }
  std::vector<ID> soft;
  std::vector<ID> priorityHard, priorityDomains;
  size_t literals = header + size_t(instructions) * 16;
  size_t domainsOffset =
      literals + (wide ? size_t(read32(program + 24)) * 8 : 0);
  if (flags & TALOS_RT_RANDOM_PROGRAM_HAS_SOLVE_BEFORE)
    domainsOffset += TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE +
                     size_t(read32(program + domainsOffset)) *
                         (wide ? assignmentWords * 16 +
                                     TALOS_RT_RANDOM_SOLVE_EDGE_TAIL_SIZE_V2
                               : TALOS_RT_RANDOM_SOLVE_EDGE_SIZE);

  PriorityInputs sourceInputs;
  std::vector<PackedArgumentRange> ranges;
  if (functionPriority &&
      !readPriorityInputs(program, programSize, header, instructions, width,
                          domainsOffset, sourceInputs, captureCount,
                          dynamicMasks, &ranges))
    return SamplerResult::Unavailable;
  for (auto &entry : sourceInputs) {
    PriorityInput &input = entry.second;
    if (!input.maskCapture)
      continue;
    size_t capture = input.maskCapture - 1;
    for (OrderMask *row : {&input.references, &input.arguments}) {
      size_t captureOffset = wide ? captureOffsets[capture] : capture;
      unsigned captureWidth = wide ? captureWidths[capture] : 64;
      size_t captureWords = (uint64_t(captureWidth) + 63) / 64;
      for (size_t word = 0; word != assignmentWords; ++word) {
        uint64_t mask =
            word < captureWords ? captures[captureOffset + word] : 0;
        if (word + 1 == captureWords && captureWidth % 64)
          mask &= (uint64_t{1} << (captureWidth % 64)) - 1;
        (*row)[word] &= mask;
      }
      ++capture;
    }
    for (size_t word = 0; word != assignmentWords; ++word)
      if (input.arguments[word] & ~input.references[word])
        return SamplerResult::Unavailable;
  }
  std::vector<WeightedGroup> weightedGroups;
  if (weighted) {
    if (domainsOffset > programSize ||
        programSize - domainsOffset < TALOS_RT_RANDOM_DIST_HEADER_SIZE)
      return SamplerResult::Unavailable;
    size_t records = read32(program + domainsOffset + 4);
    if (records >
        (programSize - domainsOffset - TALOS_RT_RANDOM_DIST_HEADER_SIZE) /
            TALOS_RT_RANDOM_DIST_RECORD_SIZE)
      return SamplerResult::Unavailable;
    size_t footerSize = TALOS_RT_RANDOM_DIST_HEADER_SIZE +
                        records * TALOS_RT_RANDOM_DIST_RECORD_SIZE;
    if (!parseWeightedGroups(program + domainsOffset, footerSize, width,
                             captureCount, weightedGroups))
      return SamplerResult::Unavailable;
    domainsOffset += footerSize;
  }
  // IEEE 1800-2023 18.5.3 distributes the value of any integral expression.
  // An expression target gets one auxiliary variable per exported bit,
  // constrained equal to that bit. Auxiliaries are numbered after the
  // assignment, are never written back, and leave every model count unchanged.
  std::vector<Bits> expressionTargets(weightedGroups.size());
  for (unsigned index = 0; index != instructions; ++index) {
    const uint8_t *p = program + header + size_t(index) * 16;
    if (p[0] != TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1)
      continue;
    unsigned operand = read32(p + (wide ? 8 : 4));
    uint64_t auxiliary = wide ? read32(p + 12) : read64(p + 8);
    if (roots[index] == missing || operand >= weightedGroups.size() ||
        !weightedGroups[operand].expressionTarget ||
        auxiliary != expressionTargets[operand].size())
      return SamplerResult::Invalid;
    expressionTargets[operand].push_back(roots[index]);
  }
  std::vector<ID> auxiliaryEquivalences;
  std::vector<std::vector<size_t>> auxiliarySupport(booleanBits.size());
  for (size_t group = 0; group != weightedGroups.size(); ++group) {
    WeightedGroup &distribution = weightedGroups[group];
    if (expressionTargets[group].size() !=
        (distribution.expressionTarget ? distribution.width : 0))
      return SamplerResult::Invalid;
    if (!distribution.expressionTarget)
      continue;
    std::vector<size_t> support =
        circuitSupport(circuit, expressionTargets[group]);
    distribution.targetOffset = static_cast<uint32_t>(variable.size());
    for (ID bit : expressionTargets[group]) {
      ID input = circuit.input(PlanOpcode::RandomBit,
                               static_cast<uint32_t>(variable.size()),
                               static_cast<uint32_t>(booleanBits.size()));
      physicalBits.push_back(static_cast<unsigned>(variable.size()));
      variable.push_back(input);
      booleanBits.push_back(input);
      auxiliarySupport.push_back(support);
      auxiliaryEquivalences.push_back(circuit.exclusiveOr(input, bit) ^ 1);
    }
  }
  Formula f(circuit, booleanBits, work);
  f.prepared = prepared ? &*prepared : nullptr;
  f.physicalBits = physicalBits;
  f.auxiliarySupport = std::move(auxiliarySupport);
  std::vector<Formula::FreeField> freeFields;
  for (uint32_t index = 0; index != plan.freeFieldCount; ++index) {
    const uint8_t *p =
        plan.freeFields + size_t(index) * random::samplerFreeFieldSize;
    freeFields.push_back({handle(read32(p)), read32(p + 4), read32(p + 8)});
  }
  f.setFreeFields(std::move(freeFields));
  for (ID equivalence : auxiliaryEquivalences)
    f.require(equivalence);
  std::vector<ID> distributionGuards(weightedGroups.size(), missing);
  std::vector<Bits> expressionWeights(captureCount);
  std::vector<Bits> expressionBounds;
  std::vector<const PriorityInput *> hardInputs;
  std::vector<const PriorityInput *> softInputs;
  for (unsigned index = 0; index != instructions; ++index) {
    const uint8_t *p = program + header + size_t(index) * 16;
    unsigned opcode = p[0];
    if (roots[index] == missing)
      continue;
    unsigned operand = read32(p + (wide ? 8 : 4));
    uint64_t auxiliary = wide ? read32(p + 12) : read64(p + 8);
    if (opcode == TALOS_RT_RANDOM_END_DIST_WEIGHT_BIT_V1 ||
        opcode == TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1) {
      if (!weighted || operand >= captureCount)
        return SamplerResult::Invalid;
      bool isBound = opcode == TALOS_RT_RANDOM_END_DIST_BOUND_BIT_V1;
      if (isBound && expressionBounds.empty())
        expressionBounds.resize(captureCount);
      Bits &output =
          isBound ? expressionBounds[operand] : expressionWeights[operand];
      if (auxiliary != output.size())
        return SamplerResult::Invalid;
      output.push_back(roots[index]);
      continue;
    }
    if (opcode == TALOS_RT_RANDOM_END_DIST_TARGET_BIT_V1)
      continue;
    if (opcode == TALOS_RT_RANDOM_END_DIST_GUARD_V1) {
      if (!weighted || operand >= distributionGuards.size() ||
          distributionGuards[operand] != missing)
        return SamplerResult::Invalid;
      distributionGuards[operand] = roots[index];
      continue;
    }
    bool enabled = operand == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
                   (constraintMask & (uint64_t{1} << operand)) == 0;
    ID predicate = enabled ? roots[index] : 1;
    auto source = sourceInputs.find(index);
    const PriorityInput *input =
        enabled && source != sourceInputs.end() ? &source->second : nullptr;
    if (opcode == TALOS_RT_RANDOM_END_HARD_V1) {
      if (functionPriority) {
        priorityHard.push_back(predicate);
        hardInputs.push_back(input);
      } else
        f.require(predicate);
    } else {
      if (auxiliary >= instructions)
        return SamplerResult::Invalid;
      if (auxiliary >= soft.size()) {
        soft.resize(auxiliary + 1, missing);
        softInputs.resize(auxiliary + 1, nullptr);
      }
      soft[auxiliary] = predicate;
      softInputs[auxiliary] = input;
    }
  }
  for (WeightedGroup &group : weightedGroups) {
    if (!expressionBounds.empty())
      for (const auto &item : group.items)
        for (const auto &interval : item.intervals)
          if (interval.captures &&
              (!expressionBounds[interval.captures->lower].empty() ||
               !expressionBounds[interval.captures->upper].empty()))
            group.hasExpressionBounds = true;
    if (!group.hasExpressionBounds &&
        !resolveWeightedIntervals(group, [&](uint64_t index, uint64_t &value) {
          if (captureWidths && captureWidths[index] != 64)
            return false;
          value = captures[captureOffsets[index]];
          return true;
        }))
      return SamplerResult::Unavailable;
  }
  for (const WeightedGroup &group : weightedGroups)
    for (const WeightedItem &item : group.items)
      if (item.expressionWeight &&
          expressionWeights[item.weightCapture].size() !=
              (captureWidths ? captureWidths[item.weightCapture] : 64))
        return SamplerResult::Invalid;
  if (flags & TALOS_RT_RANDOM_PROGRAM_HAS_DOMAINS) {
    size_t offset = domainsOffset;
    if (offset > programSize || programSize - offset < 8)
      return SamplerResult::Invalid;
    unsigned groups = read32(program + offset),
             records = read32(program + offset + 4);
    std::vector<ID> domains(groups, 0);
    std::vector<bool> active(groups, false);
    for (unsigned index = 0; index != records; ++index) {
      const uint8_t *p = program + offset + 8 + size_t(index) * 32;
      random::DomainRecord decoded;
      if (!random::readDomainRecord(p, width, wide, program + literals,
                                    wide ? read32(program + 24) : 0, nullptr,
                                    decoded) ||
          decoded.group >= groups)
        return SamplerResult::Invalid;
      unsigned group = decoded.group, target = decoded.targetOffset;
      ID match = 1;
      for (unsigned bit = 0; bit != decoded.width; ++bit) {
        active[group] =
            active[group] ||
            ((mutableMask[(target + bit) / 64] >> ((target + bit) % 64)) & 1) !=
                0;
        if ((decoded.maskWord(bit / 64) >> (bit % 64)) & 1)
          match = circuit.conjunction(
              match,
              variable[target + bit] ^
                  ID(!((decoded.valueWord(bit / 64) >> (bit % 64)) & 1)));
      }
      domains[group] = circuit.disjunction(domains[group], match);
    }
    for (unsigned group = 0; group != groups; ++group)
      if (active[group]) {
        if (functionPriority)
          priorityDomains.push_back(domains[group]);
        else
          f.require(domains[group]);
      }
  }
  if (cyclic) {
    if (!exact || functionPriority)
      return SamplerResult::Unavailable;
    // Only hard positive-weight support constrains a cyclic choice. Ordinary
    // soft preferences and probability masses are resolved after cyclic fields
    // are frozen. Support is a conjunction of groups, without a Cartesian
    // product of their weighted alternatives.
    for (size_t groupIndex = 0; groupIndex != weightedGroups.size();
         ++groupIndex) {
      const WeightedGroup &group = weightedGroups[groupIndex];
      if (group.hasExpressionBounds || group.softPriority != UINT32_MAX ||
          (group.constraintBlock != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 &&
           ((constraintMask >> group.constraintBlock) & 1)))
        continue;
      Bits field(variable.begin() + group.targetOffset,
                 variable.begin() + group.targetOffset + group.width);
      if (group.isSigned)
        field.back() ^= 1;
      ID support = 0;
      for (const WeightedItem &item : group.items) {
        unsigned weightWidth =
            captureWidths ? captureWidths[item.weightCapture] : 64;
        ID positive = 0;
        if (item.expressionWeight) {
          if (expressionWeights[item.weightCapture].size() != weightWidth)
            return SamplerResult::Invalid;
          for (ID bit : expressionWeights[item.weightCapture])
            positive = circuit.disjunction(positive, bit);
        } else
          for (size_t word = 0; word != (uint64_t(weightWidth) + 63) / 64;
               ++word)
            if (captures[captureOffsets[item.weightCapture] + word] != 0)
              positive = 1;
        if (!positive)
          continue;
        for (const WeightedInterval &interval : item.intervals) {
          ID region = interval.cardinality == 0
                          ? 1
                          : circuit.conjunction(
                                f.atLeast(field, interval.lower),
                                f.atMost(field, interval.lower +
                                                    interval.cardinality - 1));
          support = circuit.disjunction(support,
                                        circuit.conjunction(region, positive));
        }
      }
      ID guard = distributionGuards[groupIndex] == missing
                     ? 1
                     : distributionGuards[groupIndex];
      f.require(circuit.disjunction(guard ^ 1, support));
    }
    return f.cyclic(*cyclic,
                    cyclicIdentity(program, fullProgramSize, constraintMask),
                    width, start, mutableMask, *randomState, assignment);
  }
  if (functionPriority) {
    size_t offset = literals + (wide ? size_t(read32(program + 24)) * 8 : 0);
    uint32_t count = read32(program + offset);
    const uint8_t *cursor =
        program + offset + TALOS_RT_RANDOM_SOLVE_EDGE_HEADER_SIZE;
    std::vector<SolveOrderEdge> edges;
    std::set<std::tuple<uint32_t, bool, OrderMask, OrderMask>> seenEdges;
    auto appendEdge = [&](SolveOrderEdge edge) {
      if (seenEdges
              .emplace(edge.block, edge.functionPriority, edge.before,
                       edge.after)
              .second)
        edges.push_back(std::move(edge));
    };
    bool sawOrigin = false;
    for (uint32_t index = 0; index != count; ++index) {
      SolveOrderEdge edge;
      for (OrderMask *mask : {&edge.before, &edge.after})
        for (size_t word = 0; word != assignmentWords; ++word) {
          mask->push_back(read64(cursor));
          cursor += 8;
        }
      edge.block = read32(cursor);
      uint32_t edgeFlags = read32(cursor + 4);
      edge.functionPriority =
          (edgeFlags & TALOS_RT_RANDOM_SOLVE_EDGE_FUNCTION_PRIORITY) != 0;
      uint32_t origin = edgeFlags >> TALOS_RT_RANDOM_SOLVE_EDGE_ORIGIN_SHIFT;
      sawOrigin |= origin != 0;
      if (!validateSolveEdgeOrigin(edgeFlags, origins, edge.block, sourceInputs,
                                   program, header, wide))
        return SamplerResult::Invalid;
      cursor += 8;
      if ((dynamicMasks || origin) && edge.functionPriority) {
        auto appendLive = [&](uint32_t index, const PriorityInput &input) {
          // Retain only the paths that coexist in one enabled source atom.
          // A live selected-bit call cannot activate the remaining bits of
          // an inactive whole-field edge and merge unrelated order nodes.
          uint32_t block =
              read32(program + header + size_t(index) * 16 + (wide ? 8 : 4));
          if (block != edge.block ||
              (block != TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 &&
               ((constraintMask >> block) & 1)))
            return;
          SolveOrderEdge filtered{OrderMask(assignmentWords),
                                  OrderMask(assignmentWords), edge.block, true};
          bool before = false, after = false;
          for (size_t word = 0; word != assignmentWords; ++word) {
            filtered.before[word] = input.arguments[word] & edge.before[word];
            // An owned edge already identifies its nonargument target.
            // Another call may also use that target as an argument in the
            // same atom; subtracting the union would erase a real chain or
            // circular dependency. Legacy edges lack this source identity.
            filtered.after[word] =
                input.references[word] & edge.after[word] &
                (origin ? UINT64_MAX : ~input.arguments[word]);
            before |= filtered.before[word] != 0;
            after |= filtered.after[word] != 0;
          }
          if (before && after)
            appendEdge(std::move(filtered));
        };
        if (origin) {
          appendLive(origin - 1, sourceInputs.find(origin - 1)->second);
        } else {
          for (const auto &entry : sourceInputs)
            appendLive(entry.first, entry.second);
        }
        continue;
      }
      appendEdge(std::move(edge));
    }
    if (origins && !sawOrigin)
      return SamplerResult::Invalid;
    return f.prioritized(booleanBits, physicalBits, priorityHard, soft,
                         hardInputs, softInputs, priorityDomains, ranges, edges,
                         start, mutableMask, assignmentWords, constraintMask,
                         *randomState, assignment, functionStage);
  }
  for (size_t priority = 0; priority != soft.size(); ++priority)
    if (soft[priority] != missing)
      preferences.push_back({{priority}, soft[priority], false});
  std::sort(preferences.begin(), preferences.end(),
            [](const Preference &left, const Preference &right) {
              return left.place < right.place;
            });
  bool hasSoft = !preferences.empty();
  if (weighted) {
    f.distributed.assign(booleanBits.size(), false);
    for (const WeightedGroup &group : weightedGroups)
      if (group.constraintBlock == TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1 ||
          !((constraintMask >> group.constraintBlock) & 1))
        for (size_t bit = 0; bit != booleanBits.size(); ++bit)
          if (physicalBits[bit] >= group.targetOffset &&
              physicalBits[bit] - group.targetOffset < group.width)
            f.distributed[bit] = true;
  }
  // Preferences and distributions are decided against a satisfiable
  // relation; plain ordered sampling detects an empty one itself. The first
  // solve-before layer is decided first in any case; projecting onto it
  // lets the inputs it guards be checked apart.
  if (hasSoft || weighted) {
    std::vector<bool> separators(booleanBits.size(), false);
    if (orderedLayerCount)
      for (size_t bit = 0; bit != booleanBits.size(); ++bit)
        separators[bit] = physicalBits[bit] < width &&
                          ((orderedMasks[physicalBits[bit] / 64] >>
                            (physicalBits[bit] % 64)) &
                           1);
    auto result = f.check(&separators);
    if (result != SamplerResult::Satisfiable)
      return result;
  }
  // IEEE 1800-2023 18.5.13.1: retain each preference, highest priority
  // first, that stays satisfiable with the hard constraints and every
  // preference retained before it. Preferences over independent inputs are
  // decided in independent relations, one per input component. A later
  // iteration of a foreach has the higher priority.
  std::vector<bool> retainedSoft(soft.size(), false);
  if (hasSoft) {
    InputPartition partition(circuit, booleanBits.size());
    std::vector<ID> parts = f.conjuncts();
    std::vector<size_t> partInputs, softComponents;
    for (ID part : parts)
      partInputs.push_back(partition.join(part));
    for (const Preference &preference : preferences)
      softComponents.push_back(partition.join(preference.predicate));
    std::unordered_map<size_t, ID> componentHard;
    for (size_t index = 0; index != parts.size(); ++index)
      if (partInputs[index] != InputPartition::none) {
        ID &hard =
            componentHard.try_emplace(partition.find(partInputs[index]), 1)
                .first->second;
        hard = circuit.conjunction(hard, parts[index]);
      }
    // The preferences of each component, the first to decide first.
    std::map<size_t, std::vector<size_t>> components;
    std::vector<bool> retained(preferences.size());
    for (size_t index = preferences.size(); index-- != 0;)
      if (softComponents[index] == InputPartition::none)
        retained[index] = preferences[index].predicate != 0;
      else
        components[partition.find(softComponents[index])].push_back(index);
    for (const auto &[component, members] : components) {
      ID hard = componentHard.try_emplace(component, 1).first->second;
      CircuitMark mark(circuit);
      SolverWork before = work;
      // The diagram of the hard constraints decides all preferences. Where it
      // takes long, each is decided by itself: one that fixes inputs often
      // leaves a relation that is easy to solve, and trials find solutions of
      // others. The last two ways may take all of the solver limit, so they
      // are only for what the first two leave open.
      enum class Way { BriefDiagram, BrieflyEach, Diagram, Each };
      Way way = f.exceedsLimit(hard, f.briefly) ? Way::BrieflyEach
                                                : Way::BriefDiagram;
      bool isTooLarge = false;
      std::optional<PartDiagram> relation;
      size_t gates = 0;
      std::vector<ID> accepted;
      auto acceptIntoHard = [&] {
        for (ID other : accepted)
          hard = circuit.conjunction(hard, other);
        accepted.clear();
      };
      for (size_t index : members) {
        ID predicate = preferences[index].predicate;
        bool keeps = false, decided = false;
        if (way == Way::BriefDiagram) {
          bool built = true;
          if (!relation) {
            gates = circuit.getNodes().size();
            relation.emplace(circuit, booleanBits, work, maxDiagramBytes);
            relation->work.brief = true;
            built = relation->build(hard);
            if (!built && relation->work.exhausted())
              f.rememberExceeding(hard, f.briefly);
          }
          // Another way to build the same diagram would not help to extend it.
          isTooLarge = built;
          decided =
              built && relation->counter.conjoinIfSatisfiable(predicate, keeps);
          if (relation->work.exhausted()) {
            decided = false;
            relation.reset();
            circuit.truncate(gates);
            way = Way::BrieflyEach;
          } else if (!decided) {
            return SamplerResult::Invalid;
          }
        }
        if (way == Way::BrieflyEach) {
          acceptIntoHard();
          std::optional<bool> exists =
              f.existsBriefly(circuit.conjunction(hard, predicate));
          decided = exists.has_value();
          keeps = exists.value_or(false);
          if (!decided)
            way = isTooLarge || f.exceedsLimit(hard, f.circumstances())
                      ? Way::Each
                      : Way::Diagram;
        }
        if (way == Way::Diagram) {
          bool built = true;
          if (!relation) {
            auto circumstances = f.circumstances();
            gates = circuit.getNodes().size();
            relation.emplace(circuit, booleanBits, work, maxDiagramBytes);
            built = relation->build(hard);
            if (relation->work.exhausted())
              f.rememberExceeding(hard, circumstances);
          }
          decided =
              built && relation->counter.conjoinIfSatisfiable(predicate, keeps);
          if (relation->work.exhausted()) {
            decided = false;
            relation.reset();
            circuit.truncate(gates);
            way = Way::Each;
          } else if (!decided) {
            return SamplerResult::Invalid;
          }
        }
        if (way == Way::Each && !decided) {
          acceptIntoHard();
          SamplerResult status =
              f.existsAfter(circuit.conjunction(hard, predicate), before);
          if (status != SamplerResult::Satisfiable &&
              status != SamplerResult::Unsatisfiable)
            return status;
          keeps = status == SamplerResult::Satisfiable;
        }
        if (keeps)
          accepted.push_back(predicate);
        retained[index] = keeps;
      }
    }
    for (size_t index = preferences.size(); index-- != 0;)
      if (retained[index]) {
        f.require(preferences[index].predicate);
        if (!preferences[index].ofRow)
          retainedSoft[preferences[index].place.front()] = true;
      }
  }
  if (weighted)
    return f.weighted(
        width, variable, booleanBits, physicalBits, weightedGroups,
        distributionGuards, expressionWeights, expressionBounds, retainedSoft,
        constraintMask, captures, captureWidths, captureOffsets, start,
        mutableMask, *randomState, orderedMasks, orderedLayerCount, assignment);
  if (prepared) {
    // Cache admission allocates too. Keep the sample tentative until both
    // sampling and admission finish, just as the uncached solver does.
    talos_rt_random_state_v1 nextState = *randomState;
    std::vector<uint64_t> words(assignmentWords);
    SamplerResult result =
        f.ordered(width, start, mutableMask, nextState, orderedMasks,
                  orderedLayerCount, words.data());
    if (result == SamplerResult::Satisfiable && !work.exhausted()) {
      uniformCache.remember(program, std::move(*prepared));
      std::copy(words.begin(), words.end(), assignment);
      *randomState = nextState;
    }
    return result;
  }
  return f.ordered(width, start, mutableMask, *randomState, orderedMasks,
                   orderedLayerCount, assignment);
}

SamplerResult sampleRandomPlan(
    const uint8_t *program, size_t programSize, const uint64_t *start,
    const uint64_t *mutableMask, size_t assignmentWords,
    uint64_t constraintMask, const uint64_t *captures,
    const uint32_t *captureWidths, size_t captureCount, uint64_t *assignment,
    talos_rt_random_state_v1 *randomState, const uint64_t *orderedMasks,
    size_t orderedLayerCount, CyclicSampleRequest *cyclic,
    const random::SamplerPlanView *validatedPlan,
    FunctionStageSampleRequest *functionStage, talos_rt_context *context) {
  // The next calls for a constraint start with the method that built its
  // relations. The key may be stale, as this only decides how fast they are.
  constexpr size_t maxWalkPrograms = 1024;
  thread_local std::unordered_map<const uint8_t *, uint64_t> programWalkSteps;
  auto known = programWalkSteps.find(program);
  SolverWork work(maxSolverSteps, maxDiagramBytes);
  if (known != programWalkSteps.end())
    work.aloneWalkSteps = known->second;
  SamplerResult result =
      samplePlan(program, programSize, start, mutableMask, assignmentWords,
                 constraintMask, captures, captureWidths, captureCount,
                 assignment, randomState, orderedMasks, orderedLayerCount,
                 cyclic, validatedPlan, functionStage, context, work);
  if (work.builtByGates != work.builtByLongWalk &&
      programWalkSteps.size() < maxWalkPrograms)
    programWalkSteps[program] =
        work.builtByGates ? SolverWork::shortWalkSteps : maxSolverSteps;
  // Whatever the sampler concluded from an unfinished diagram is void.
  return work.exhausted() ? SamplerResult::Exhausted : result;
}

} // namespace talos::runtime
