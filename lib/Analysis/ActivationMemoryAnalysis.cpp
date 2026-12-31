//===- ActivationMemoryAnalysis.cpp - Context-partitioned memory facts ----===//
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Analysis/Liveness.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/BoundedLoopAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/ElementWatchTable.h"
#include "talos/Runtime/OutputItemFlags.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/IntrusiveRefCntPtr.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/ADT/bit.h"
#include <algorithm>
#include <cassert>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <set>

using namespace mlir;
namespace talos::analysis {
namespace {
using Range = ActivationMemoryAnalysis::Range;
using Ranges = ActivationMemoryAnalysis::Ranges;
using ElementKey = ActivationMemoryAnalysis::ElementKey;
using DependencyMode = ActivationMemoryAnalysis::DependencyMode;

/// Normalized set of container element keys carried inside the forward memory
/// lattice. Widens per container root to `Kind::Whole` if a container exceeds
/// `maxKeysPerContainer` distinct entries so lattice height stays bounded.
struct ElementKeySet {
  static constexpr size_t maxKeysPerContainer = 256;
  SmallVector<ElementKey> entries;

  bool overlaps(const ElementKey &key) const {
    return llvm::any_of(entries, [&](const ElementKey &existing) {
      return existing.overlaps(key);
    });
  }
  bool insert(const ElementKey &key) {
    SmallVector<ElementKey> next = entries;
    next.push_back(key);
    normalize(next);
    if (next == entries)
      return false;
    entries = std::move(next);
    return true;
  }
  bool uniteWith(const ElementKeySet &other) {
    if (other.entries.empty())
      return false;
    SmallVector<ElementKey> next = entries;
    llvm::append_range(next, other.entries);
    normalize(next);
    if (next == entries)
      return false;
    entries = std::move(next);
    return true;
  }

private:
  static void normalize(SmallVector<ElementKey> &items) {
    if (items.size() <= 1)
      return;
    llvm::sort(items);
    items.erase(std::unique(items.begin(), items.end()), items.end());
    // Collapse entries subsumed by Whole or wholeElement, coalesce adjacent
    // bit ranges on the same element, and widen oversized containers.
    SmallVector<ElementKey> out;
    for (size_t i = 0; i < items.size();) {
      Range container = items[i].container;
      size_t groupEnd = i + 1;
      while (groupEnd < items.size() && items[groupEnd].container == container)
        ++groupEnd;
      bool hasWhole = false;
      for (size_t j = i; j < groupEnd; ++j)
        if (items[j].kind == ElementKey::Kind::Whole) {
          hasWhole = true;
          break;
        }
      if (hasWhole) {
        out.push_back(ElementKey::whole(container));
        i = groupEnd;
        continue;
      }
      size_t startOut = out.size();
      for (size_t j = i; j < groupEnd;) {
        const ElementKey &head = items[j];
        size_t keyEnd = j + 1;
        while (keyEnd < groupEnd && items[keyEnd].kind == head.kind &&
               items[keyEnd].intKey == head.intKey &&
               items[keyEnd].stringKey == head.stringKey)
          ++keyEnd;
        bool hasWholeElem = false;
        for (size_t k = j; k < keyEnd; ++k)
          if (items[k].wholeElement) {
            hasWholeElem = true;
            break;
          }
        if (hasWholeElem) {
          ElementKey full = head;
          full.low = 0;
          full.width = 0;
          full.wholeElement = true;
          out.push_back(std::move(full));
          j = keyEnd;
          continue;
        }
        SmallVector<ElementKey> slices(items.begin() + j,
                                       items.begin() + keyEnd);
        llvm::sort(slices, [](const ElementKey &a, const ElementKey &b) {
          return std::tie(a.low, a.width) < std::tie(b.low, b.width);
        });
        for (const ElementKey &slice : slices) {
          if (out.size() > startOut &&
              out.back().container == slice.container &&
              out.back().kind == slice.kind &&
              out.back().intKey == slice.intKey &&
              out.back().stringKey == slice.stringKey &&
              !out.back().wholeElement &&
              slice.low <= out.back().low + out.back().width) {
            uint64_t high = std::max(out.back().low + out.back().width,
                                     slice.low + slice.width);
            out.back().width = high - out.back().low;
          } else {
            out.push_back(slice);
          }
        }
        j = keyEnd;
      }
      if (out.size() - startOut > maxKeysPerContainer) {
        out.resize(startOut);
        out.push_back(ElementKey::whole(container));
      }
      i = groupEnd;
    }
    items = std::move(out);
  }
};
// Provenance spans include target ABI holes so adjacent typed views use the
// same offsets as lowering. Those holes are not language values. Keep their
// geometry, but exclude them from dependencies and definite-write coverage.
// Cache the mask by immutable type; most scalar/packed types need no mask.
class LogicalLanes {
public:
  /// Above this many logical lanes a type keeps every provenance lane, as an
  /// unrepresentable mask does.
  static constexpr size_t maximumLogicalLanes = 1024;
  ArrayRef<Range> get(Type type) {
    auto array = dyn_cast<sim::UnpackedArrayType>(type);
    auto record = dyn_cast<sim::UnpackedStructType>(type);
    if ((!array || !array.getLayout()) && (!record || !record.getLayout()))
      return {};
    auto [entry, inserted] = lanes.try_emplace(type);
    if (inserted) {
      entry->second = std::make_unique<Ranges>();
      auto width = sim::getProvenanceSpan(type);
      // An unrepresentable mask conservatively keeps every provenance lane.
      if (!width || !*width || *width > UINT_MAX)
        return {};
      // Each lane is a separate relation at every node that touches the
      // type. Past the cap, the padding precision is not worth that cost.
      auto runs = getLogicalStorageRuns(type, maximumLogicalLanes);
      if (!runs ||
          (runs->size() == 1 && runs->front().first == 0 &&
           runs->front().second == *getSimulationStorageBitWidth(type)))
        return {};
      for (auto [low, laneWidth] : *runs)
        entry->second->push_back({0, low, laneWidth});
    }
    return *entry->second;
  }
  Ranges access(Type type, Range span, bool exact) {
    auto valid = exact ? get(type) : ArrayRef<Range>{};
    if (valid.empty())
      return {span};
    Ranges result;
    for (auto lane : valid)
      result.push_back({span.root, span.low + lane.low, lane.width});
    return result;
  }

private:
  DenseMap<Type, std::unique_ptr<Ranges>> lanes;
};
// Forward value dependence, with exact lane correspondence for loads and
// aggregate projections. Unknown pure operations conservatively make every
// result lane depend on all operand sources. Inserting a value kills only the
// overwritten lanes; published values and control decisions expose their
// remaining sources. Both four-state planes share the same logical bit range.
struct Influence {
  uint64_t low, width;
  Range source;
  /// Each lane depends only on the corresponding source lane. Such a relation
  /// spans as many source lanes as lanes: source.width == width.
  bool identity;
  /// Moreover, on every path the lane is that source lane's incoming value,
  /// unchanged. Lane-aligned bitwise operations keep `identity` only.
  bool copy = false;
  bool operator==(const Influence &other) const {
    return low == other.low && width == other.width && source == other.source &&
           identity == other.identity && copy == other.copy;
  }
};
using Influences = SmallVector<Influence>;
uint64_t valueSpan(Value value) {
  return sim::getProvenanceSpan(value.getType()).value_or(1);
}
Ranges sources(ArrayRef<Influence> influences) {
  Ranges result;
  for (const auto &influence : influences)
    result.push_back(influence.source);
  normalize(result);
  return result;
}
Influences spread(ArrayRef<Range> ranges, uint64_t width) {
  Influences result;
  for (auto source : ranges)
    result.push_back({0, width, source, false});
  return result;
}
void normalize(Influences &influences) {
  llvm::sort(influences, [](const Influence &a, const Influence &b) {
    return std::tuple(a.source.root, a.identity, a.low, a.source.low,
                      UINT64_MAX - a.width, a.source.width) <
           std::tuple(b.source.root, b.identity, b.low, b.source.low,
                      UINT64_MAX - b.width, b.source.width);
  });
  Influences merged;
  for (auto influence : influences) {
    assert((!influence.identity || influence.source.width == influence.width) &&
           "an identity relation maps lanes one to one");
    if (!merged.empty()) {
      auto &last = merged.back();
      bool sameMap =
          last.identity && influence.identity &&
          last.source.root == influence.source.root &&
          influence.low >= last.low &&
          influence.source.low >= last.source.low &&
          influence.low - last.low == influence.source.low - last.source.low;
      bool sameSource = !last.identity && !influence.identity &&
                        last.source == influence.source;
      if ((sameMap || sameSource) && influence.low <= last.low + last.width) {
        last.width =
            std::max(last.low + last.width, influence.low + influence.width) -
            last.low;
        if (last.identity)
          last.source.width = last.width;
        // A merged relation is a copy only if every contribution is one.
        last.copy = last.copy && influence.copy;
        continue;
      }
    }
    merged.push_back(influence);
  }
  influences = std::move(merged);
}
/// Appends the part of `influence` within [low, low + width), if any, moved to
/// start at `destination`.
void projectInto(Influences &result, Influence influence, uint64_t low,
                 uint64_t width, uint64_t destination) {
  uint64_t first = std::max(low, influence.low);
  uint64_t end = std::min(low + width, influence.low + influence.width);
  if (first >= end)
    return;
  if (influence.identity) {
    influence.source.low += first - influence.low;
    influence.source.width = end - first;
  }
  influence.low = destination + first - low;
  influence.width = end - first;
  result.push_back(influence);
}
Influences project(ArrayRef<Influence> input, uint64_t low, uint64_t width,
                   uint64_t destination = 0) {
  Influences result;
  for (const Influence &influence : input)
    projectInto(result, influence, low, width, destination);
  return result;
}
/// Keeps only the parts of `relations` on the `logical` lanes. Without
/// logical lanes, every lane is kept.
void keepLogicalLanes(Influences &relations, ArrayRef<Range> logical) {
  if (logical.empty())
    return;
  // The lanes ascend without overlap. Hand each relation to those it
  // touches, rather than projecting all of them onto every lane.
  Influences filtered;
  for (const Influence &influence : relations) {
    const Range *lane = llvm::partition_point(logical, [&](const Range &r) {
      return r.low + r.width <= influence.low;
    });
    for (; lane != logical.end() && lane->low < influence.low + influence.width;
         ++lane)
      projectInto(filtered, influence, lane->low, lane->width, lane->low);
  }
  relations = std::move(filtered);
  normalize(relations);
}

IntegerAttr knownIndex(Value value,
                       const DenseMap<Value, Attribute> &constants) {
  Attribute folded = constants.lookup(value);
  if (auto integer = dyn_cast_or_null<IntegerAttr>(folded))
    return integer;
  // Simulation's fold interface represents both four-state planes. An
  // integer address exists only when the unknown plane is empty.
  if (auto planes = dyn_cast_or_null<ArrayAttr>(folded);
      planes && planes.size() == 2) {
    auto bits = dyn_cast<IntegerAttr>(planes[0]);
    auto unknown = dyn_cast<IntegerAttr>(planes[1]);
    if (bits && unknown && bits.getType() == unknown.getType() &&
        unknown.getValue().isZero())
      return bits;
  }
  return {};
}

// Sparse value facts are separate from the dense reaching-definition state.
// A link projects source lanes into destination lanes, or conservatively makes
// every destination lane depend on a source interval.
enum class LaneMapping { Identity, AllToAll };
struct LaneLink {
  uint64_t low, width;
  unsigned source;
  uint64_t sourceLow, sourceWidth;
  LaneMapping mapping;
  /// An identity link that also preserves each lane's value. Lane-aligned
  /// bitwise operations are identity links but not copies.
  bool copy = true;
  bool operator==(const LaneLink &other) const {
    return std::tie(low, width, source, sourceLow, sourceWidth, mapping,
                    copy) == std::tie(other.low, other.width, other.source,
                                      other.sourceLow, other.sourceWidth,
                                      other.mapping, other.copy);
  }
};
using LaneLinks = SmallVector<LaneLink>;
bool linkLess(const LaneLink &a, const LaneLink &b) {
  return std::tie(a.source, a.mapping, a.low, a.sourceLow, a.width,
                  a.sourceWidth, a.copy) < std::tie(b.source, b.mapping, b.low,
                                                    b.sourceLow, b.width,
                                                    b.sourceWidth, b.copy);
}
void normalize(LaneLinks &links) {
  llvm::sort(links, linkLess);
  links.erase(std::unique(links.begin(), links.end()), links.end());
}
LaneLinks projectLinks(ArrayRef<LaneLink> links, uint64_t low, uint64_t width,
                       uint64_t destination = 0) {
  LaneLinks result;
  for (auto link : links) {
    uint64_t first = std::max(low, link.low);
    uint64_t end = std::min(low + width, link.low + link.width);
    if (first >= end)
      continue;
    if (link.mapping == LaneMapping::Identity) {
      link.sourceLow += first - link.low;
      link.sourceWidth = end - first;
    }
    link.low = destination + first - low;
    link.width = end - first;
    result.push_back(link);
  }
  return result;
}
struct ReachingDefinitions {
  uint64_t width;
  unsigned incoming;
  LaneLinks links;
  LaneLink identity() const {
    return {0, width, incoming, 0, width, LaneMapping::Identity};
  }
  bool operator==(const ReachingDefinitions &other) const {
    return width == other.width && incoming == other.incoming &&
           links == other.links;
  }
  bool operator!=(const ReachingDefinitions &other) const {
    return !(*this == other);
  }
};
/// Reaching definitions per tracked root. Every CFG edge and revisited row
/// copies a whole dense state, while an activation updates few roots between
/// copies. Cells are therefore shared copy-on-write: a copy only shares them,
/// a write clones just its own cell, and a join skips the cells both states
/// still share.
class ReachingMap {
  struct Cell : llvm::RefCountedBase<Cell> {
    explicit Cell(ReachingDefinitions value) : value(std::move(value)) {}
    ReachingDefinitions value;
  };
  using Ptr = llvm::IntrusiveRefCntPtr<Cell>;
  DenseMap<uint64_t, Ptr> cells;

public:
  const ReachingDefinitions *find(uint64_t root) const {
    auto found = cells.find(root);
    return found == cells.end() ? nullptr : &found->second->value;
  }
  /// The cell of `root` for writing, first unshared, or null if untracked.
  ReachingDefinitions *write(uint64_t root) {
    auto found = cells.find(root);
    if (found == cells.end())
      return nullptr;
    if (found->second->UseCount() > 1)
      found->second = llvm::makeIntrusiveRefCnt<Cell>(found->second->value);
    return &found->second->value;
  }
  const ReachingDefinitions &set(uint64_t root, ReachingDefinitions cell) {
    Ptr &slot = cells[root];
    slot = llvm::makeIntrusiveRefCnt<Cell>(std::move(cell));
    return slot->value;
  }
  /// Joins `other` into this map. Missing roots are unchanged incoming values,
  /// not bottom. Stored definition links are normalized, so their union is a
  /// linear merge, and it changed exactly when it grew.
  bool join(const ReachingMap &other) {
    bool changed = false;
    for (auto &[root, cell] : cells) {
      auto found = other.cells.find(root);
      if (found != other.cells.end() && found->second == cell)
        continue;
      const ReachingDefinitions &own = cell->value;
      if (found == other.cells.end()) {
        LaneLink identity = own.identity();
        auto position = llvm::lower_bound(own.links, identity, linkLess);
        if (position == own.links.end() || !(*position == identity)) {
          ReachingDefinitions next = own;
          next.links.insert(next.links.begin() + (position - own.links.begin()),
                            identity);
          cell = llvm::makeIntrusiveRefCnt<Cell>(std::move(next));
          changed = true;
        }
        continue;
      }
      const ReachingDefinitions &incoming = found->second->value;
      LaneLinks merged;
      merged.reserve(own.links.size() + incoming.links.size());
      std::merge(own.links.begin(), own.links.end(), incoming.links.begin(),
                 incoming.links.end(), std::back_inserter(merged), linkLess);
      merged.erase(std::unique(merged.begin(), merged.end()), merged.end());
      if (merged.size() != own.links.size()) {
        cell = llvm::makeIntrusiveRefCnt<Cell>(
            ReachingDefinitions{own.width, own.incoming, std::move(merged)});
        changed = true;
      } else if (incoming == own) {
        // Equal contents: share the cell so later joins skip it.
        cell = found->second;
      }
    }
    for (const auto &[root, cell] : other.cells) {
      if (cells.contains(root))
        continue;
      LaneLink identity = cell->value.identity();
      auto position = llvm::lower_bound(cell->value.links, identity, linkLess);
      if (position != cell->value.links.end() && *position == identity) {
        cells.try_emplace(root, cell);
      } else {
        ReachingDefinitions copy = cell->value;
        copy.links.insert(copy.links.begin() +
                              (position - cell->value.links.begin()),
                          identity);
        cells.try_emplace(root,
                          llvm::makeIntrusiveRefCnt<Cell>(std::move(copy)));
      }
      changed = true;
    }
    return changed;
  }
};
struct LaneNode {
  unsigned id;
  uint64_t width;
  Block *block;
  Operation *operation;
  LaneLinks links;
  Influences seed;
  ArrayRef<Range> logical;
};
class LaneAnchor final
    : public GenericLatticeAnchorBase<LaneAnchor, LaneNode *> {
public:
  using Base::Base;
  Location getLoc() const override {
    return getValue()->block->getParentOp()->getLoc();
  }
  void print(raw_ostream &os) const override {
    os << "activation SSA lane " << getValue()->id;
  }
};
/// The nodes to visit, by rank. The lowest rank comes first.
struct LaneWorklist {
  ProgramPoint *point = nullptr;
  DataFlowAnalysis *analysis = nullptr;
  std::set<unsigned> pending;

  void enqueue(unsigned rank, DataFlowSolver *solver) {
    if (pending.empty())
      solver->enqueue({point, analysis});
    pending.insert(rank);
  }
};
class LaneState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  /// A state with more relations than this is widened.
  static constexpr size_t maximumRelations = 256;
  /// The relations of a state that is not widened.
  Influences influences;
  /// In a widened state each lane depends on all of these source lanes. A value
  /// that a loop accumulates over an array depends on one more element in each
  /// iteration. The sets of the iterations share their common part.
  RangeSet wideSources;
  bool widened = false;
  LaneWorklist *work = nullptr;
  /// The ranks of the nodes that read this state.
  SmallVector<unsigned> consumers;
  /// Joins relations into a state that is not widened.
  ChangeResult join(ArrayRef<Influence> inputs, ArrayRef<Range> logical) {
    assert(!widened && "a widened state has no relations");
    Influences next(influences);
    llvm::append_range(next, inputs);
    normalize(next);
    if (next.size() > maximumRelations) {
      RangeSet incoming;
      incoming.unite(sources(inputs));
      return widen(incoming);
    }
    keepLogicalLanes(next, logical);
    if (next == influences)
      return ChangeResult::NoChange;
    influences = std::move(next);
    return ChangeResult::Change;
  }
  /// Joins `incoming` into the state and widens it. Widening is sticky.
  /// Otherwise repeatedly joining an exact relation into a widened one could
  /// oscillate around the limit.
  ChangeResult widen(const RangeSet &incoming) {
    bool changed = !widened;
    widened = true;
    wideSources.unite(sources(influences));
    influences.clear();
    changed |= wideSources.uniteWith(incoming);
    return changed ? ChangeResult::Change : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    os << influences.size() << " lane relations"
       << (widened ? ", widened" : "");
  }

protected:
  void onUpdate(DataFlowSolver *solver) const override {
    AnalysisState::onUpdate(solver);
    for (unsigned rank : consumers)
      work->enqueue(rank, solver);
  }
};
/// Solves the lanes of every representative node. A forwarding node shares
/// its representative's anchor and state.
///
/// One MLIR program point holds a node for each iteration of a bounded loop,
/// and a value that the loop accumulates passes from one iteration to the
/// next. Visiting the nodes point by point would move it on by one iteration
/// per round and visit all iterations in each round. The nodes are therefore
/// visited in reverse post-order of their links, sources first, so a graph
/// without cycles is solved in one round.
class SparseLaneDataflow final : public DataFlowAnalysis {
public:
  SparseLaneDataflow(DataFlowSolver &solver,
                     ArrayRef<std::unique_ptr<LaneNode>> nodes,
                     ArrayRef<unsigned> representatives)
      : DataFlowAnalysis(solver), nodes(nodes),
        representatives(representatives) {
    registerAnchorKind<LaneAnchor>();
  }
  LogicalResult initialize(Operation *top) override {
    states.resize(nodes.size());
    for (const auto &node : nodes)
      if (isRepresentative(*node))
        states[node->id] =
            getOrCreate<LaneState>(getLatticeAnchor<LaneAnchor>(node.get()));
    for (const auto &node : nodes)
      if (!isRepresentative(*node))
        states[node->id] = states[representatives[node->id]];
    // Register each node-to-node dependency once, even when several lane
    // projections read the same source.
    SmallVector<SmallVector<unsigned, 2>> readers(nodes.size());
    for (const auto &node : nodes)
      if (isRepresentative(*node))
        for (const auto &link : node->links)
          if (readers[link.source].empty() ||
              readers[link.source].back() != node->id)
            readers[link.source].push_back(node->id);
    order = reversePostOrder(readers);
    SmallVector<unsigned> ranks(nodes.size());
    for (auto [rank, id] : llvm::enumerate(order))
      ranks[id] = rank;
    work.point = getProgramPointBefore(&top->getRegion(0).front());
    work.analysis = this;
    for (unsigned id : order) {
      states[id]->work = &work;
      for (unsigned reader : readers[id])
        states[id]->consumers.push_back(ranks[reader]);
      work.pending.insert(work.pending.end(), ranks[id]);
    }
    for (const auto &node : nodes) {
      if (!isRepresentative(*node))
        continue;
      auto *state = states[node->id];
      propagateIfChanged(state, state->join(node->seed, node->logical));
    }
    return visit(work.point);
  }
  LogicalResult visit(ProgramPoint *) override {
    while (!work.pending.empty()) {
      unsigned id = order[*work.pending.begin()];
      work.pending.erase(work.pending.begin());
      ++visits;
      auto &node = *nodes[id];
      auto *state = states[id];
      // A widened state keeps only source ranges; skip the relations.
      if (state->widened || llvm::any_of(node.links, [&](const auto &link) {
            return carriesTooMany(link);
          })) {
        propagateIfChanged(state, state->widen(incomingSources(node)));
        continue;
      }
      Influences next;
      for (const auto &link : node.links)
        llvm::append_range(next, carried(link));
      propagateIfChanged(state, state->join(next, node.logical));
    }
    return success();
  }
  const LaneState &getState(unsigned id) const { return *states[id]; }
  unsigned getVisitCount() const { return visits; }
  /// The lanes of a node in `window`, without the padding.
  Ranges getLanes(unsigned id, Range window) const {
    const LaneNode &node = *nodes[representatives[id]];
    if (node.logical.empty())
      return intersect({{0, 0, node.width}}, {window});
    return intersect(node.logical, {window});
  }

private:
  bool isRepresentative(const LaneNode &node) const {
    return representatives[node.id] == node.id;
  }
  /// The representative nodes, each before its readers except on a cycle.
  SmallVector<unsigned>
  reversePostOrder(ArrayRef<SmallVector<unsigned, 2>> readers) const {
    SmallVector<unsigned> result;
    BitVector visited(nodes.size());
    // A node on the current path, and the number of its readers followed.
    SmallVector<std::pair<unsigned, unsigned>> path;
    for (const auto &node : nodes) {
      if (!isRepresentative(*node) || visited.test(node->id))
        continue;
      visited.set(node->id);
      path.push_back({node->id, 0});
      while (!path.empty()) {
        auto &[id, followed] = path.back();
        if (followed == readers[id].size()) {
          result.push_back(id);
          path.pop_back();
          continue;
        }
        unsigned reader = readers[id][followed++];
        if (visited.test(reader))
          continue;
        visited.set(reader);
        path.push_back({reader, 0});
      }
    }
    std::reverse(result.begin(), result.end());
    return result;
  }
  /// Whether the source of `link` is widened and `link` carries one of its
  /// lanes, and so all that the source depends on.
  bool carriesWidened(const LaneLink &link) const {
    if (!states[link.source]->widened || !link.width)
      return false;
    uint64_t width = link.mapping == LaneMapping::AllToAll
                         ? link.sourceWidth
                         : std::min(link.sourceWidth, link.width);
    return !getLanes(link.source, {0, link.sourceLow, width}).empty();
  }
  /// Whether `link` alone carries more relations than a node keeps. Relations
  /// with different sources never merge.
  bool carriesTooMany(const LaneLink &link) const {
    return carriesWidened(link) &&
           states[link.source]->wideSources.hasMoreRangesThan(
               LaneState::maximumRelations);
  }
  /// The relations `link` carries into its node's lanes.
  Influences carried(const LaneLink &link) const {
    const auto *source = states[link.source];
    auto part = project(source->influences, link.sourceLow, link.sourceWidth);
    // Each lane of a widened source depends on all of its source lanes.
    if (source->widened) {
      Ranges lanes =
          getLanes(link.source, {0, link.sourceLow, link.sourceWidth});
      for (Range from : source->wideSources.toRanges())
        for (Range lane : lanes)
          part.push_back({lane.low - link.sourceLow, lane.width, from,
                          /*identity=*/false});
    }
    if (link.mapping == LaneMapping::AllToAll)
      part = spread(sources(part), link.width);
    else if (!link.copy)
      for (Influence &influence : part)
        influence.copy = false;
    return project(part, 0, link.width, link.low);
  }
  /// The source ranges of every relation the links of `node` carry.
  RangeSet incomingSources(const LaneNode &node) const {
    RangeSet result;
    // A wide node can read the same widened source through hundreds of links,
    // which are next to each other.
    std::optional<unsigned> united;
    for (const auto &link : node.links) {
      if (!states[link.source]->widened) {
        result.unite(sources(carried(link)));
      } else if (united != link.source && carriesWidened(link)) {
        result.uniteWith(states[link.source]->wideSources);
        united = link.source;
      }
    }
    return result;
  }
  ArrayRef<std::unique_ptr<LaneNode>> nodes;
  ArrayRef<unsigned> representatives;
  SmallVector<LaneState *> states;
  SmallVector<unsigned> order;
  LaneWorklist work;
  unsigned visits = 0;
};

// The dense pass records memory definitions and feasible CFG edges. SSA facts
// themselves live only at these sparse nodes. Live-in proxies connect values
// across induction contexts using MLIR liveness; they never copy value lattices
// through a CFG state. Contexts describe bounded iterations, not executable IR.
class ActivationValueGraph {
public:
  ActivationValueGraph(sim::SimFuncOp function,
                       const DenseMap<uint64_t, ArrayRef<Range>> &rootLanes,
                       const Liveness &liveness)
      : function(function), rootLanes(rootLanes), liveness(liveness) {
    unsigned ordinal = 0;
    function.walk([&](Block *block) {
      for (Value value : block->getArguments())
        ordinals[value] = ordinal++;
      for (Operation &op : *block)
        for (Value result : op.getResults())
          ordinals[result] = ordinal++;
    });
  }
  LogicalResult initialize() {
    for (Block &block : function.getBody())
      if (sim::isSuspensionOp(block.getTerminator()))
        return failure();
    if (function.getBody().hasOneBlock())
      return success();
    PostDominanceInfo postDominance(function);
    for (Block &block : function.getBody()) {
      if (!isa<cf::CondBranchOp, cf::SwitchOp>(block.getTerminator()))
        continue;
      auto *node = postDominance.getNode(&block);
      if (!node)
        return failure();
      auto *stop = node->getIDom();
      for (Block *successor : block.getSuccessors()) {
        auto *runner = postDominance.getNode(successor);
        if (!runner)
          return failure();
        while (runner && runner != stop) {
          if (Block *controlled = runner->getBlock())
            controllers[controlled].insert(&block);
          runner = runner->getIDom();
        }
      }
    }
    for (Block &block : function.getBody()) {
      SmallVector<Block *> pending{&block};
      DenseSet<Block *> visited;
      while (!pending.empty()) {
        Block *current = pending.pop_back_val();
        if (!visited.insert(current).second)
          continue;
        for (Block *controller : controllers.lookup(current)) {
          Operation *term = controller->getTerminator();
          Value condition = isa<cf::CondBranchOp>(term)
                                ? cast<cf::CondBranchOp>(term).getCondition()
                                : cast<cf::SwitchOp>(term).getFlag();
          SmallVector<Block *> users{&block};
          while (!users.empty()) {
            Block *use = users.pop_back_val();
            if (condition.getParentBlock() == use ||
                !implicitLive[use].insert(condition))
              continue;
            llvm::append_range(users, use->getPredecessors());
          }
          pending.push_back(controller);
        }
      }
    }
    return success();
  }
  void enter(Block *block, ArrayAttr context) {
    currentBlock = block;
    currentContext = context;
    currentScope = &scopeOf(block, context);
  }
  unsigned size() const { return nodes.size(); }
  unsigned getVisitCount() const { return visits; }
  /// Blocks whose context key is always empty: they belong to no proven
  /// loop and carry no live control values, so each executes in one context.
  void setSingleContextBlocks(DenseSet<Block *> blocks) {
    singleContextBlocks = std::move(blocks);
    emptyContext = ArrayAttr::get(function.getContext(), {});
  }
  /// A value defined in a single-context block has one dynamic version, so
  /// its live-in proxies would be identity copies of the definition node.
  bool hasSingleVersion(Value value) const {
    return singleContextBlocks.contains(value.getParentBlock());
  }
  unsigned valueNode(Value value, Block *block, ArrayAttr context) {
    // Entry definitions dominate the entire activation and have one value in
    // every induction context. In particular, thousands of immutable capture
    // handles must not get a live-in proxy at every block of a fused kernel.
    if (value.getParentBlock() == &function.getBody().front()) {
      block = value.getParentBlock();
      context = {};
    } else if (hasSingleVersion(value)) {
      block = value.getParentBlock();
      context = emptyContext;
    }
    DenseMap<Value, unsigned> &scope =
        currentScope && block == currentBlock && context == currentContext
            ? *currentScope
            : scopeOf(block, context);
    return valueNodeIn(scope, value, block);
  }
  /// Value nodes of one (block, induction context) scope. A fused kernel
  /// makes millions of live-in lookups; small per-scope maps keep them local.
  DenseMap<Value, unsigned> &scopeOf(Block *block, ArrayAttr context) {
    auto &scope = valueScopes[{block, context}];
    if (!scope)
      scope = std::make_unique<DenseMap<Value, unsigned>>();
    return *scope;
  }
  unsigned valueNodeIn(DenseMap<Value, unsigned> &scope, Value value,
                       Block *block) {
    auto [it, inserted] = scope.try_emplace(value, 0);
    if (inserted) {
      Operation *definition = value.getDefiningOp();
      it->second = addNode(
          valueSpan(value), block,
          definition && definition->getBlock() == block ? definition : nullptr);
      nodes[it->second]->logical = logical.get(value.getType());
    }
    return it->second;
  }
  unsigned valueNode(Value value) {
    return valueNode(value, currentBlock, currentContext);
  }
  LaneLink valueLink(Value value, uint64_t destinationWidth) {
    return {0, destinationWidth, valueNode(value),
            0, valueSpan(value), LaneMapping::AllToAll};
  }
  unsigned incomingNode(uint64_t root, uint64_t width) {
    auto [it, inserted] = incoming.try_emplace(root, 0);
    if (inserted) {
      it->second = addNode(width, &function.getBody().front(), nullptr);
      nodes[it->second]->seed.push_back(
          {0, width, {root, 0, width}, /*identity=*/true, /*copy=*/true});
      nodes[it->second]->logical = rootLanes.lookup(root);
    }
    return it->second;
  }
  void append(unsigned target, ArrayRef<LaneLink> links) {
    LaneLinks &existing = nodes[target]->links;
    // Links stay normalized. Most edges add one proxy link to a block value.
    if (links.size() == 1) {
      auto position = llvm::lower_bound(existing, links.front(), linkLess);
      if (position == existing.end() || !(*position == links.front()))
        existing.insert(position, links.front());
      return;
    }
    llvm::append_range(existing, links);
    normalize(existing);
  }
  LaneLinks controls(uint64_t width) {
    LaneLinks result;
    SmallVector<Block *> pending{currentBlock};
    DenseSet<Block *> visited;
    while (!pending.empty()) {
      Block *block = pending.pop_back_val();
      if (!visited.insert(block).second)
        continue;
      for (Block *controller : controllers.lookup(block)) {
        Operation *term = controller->getTerminator();
        Value condition = isa<cf::CondBranchOp>(term)
                              ? cast<cf::CondBranchOp>(term).getCondition()
                              : cast<cf::SwitchOp>(term).getFlag();
        result.push_back(valueLink(condition, width));
        pending.push_back(controller);
      }
    }
    return result;
  }
  void edge(Block *target, ArrayAttr targetContext, ValueRange operands,
            Value condition) {
    // A row is revisited whenever its memory state grows, but the links of
    // an edge depend only on its blocks, contexts and successor operands (the
    // condition is the terminator's own). Emit each edge once.
    if (!emittedEdges
             .insert({currentBlock, currentContext, target, targetContext,
                      operands.empty() ? nullptr
                                       : operands.getBase().getOpaqueValue()})
             .second)
      return;
    // Both live sets are fixed before solving, but a block is entered once
    // per incoming edge and context. Order its live values once.
    auto [cached, inserted] = liveIns.try_emplace(target);
    SmallVector<std::pair<Value, uint64_t>> &live = cached->second;
    if (inserted) {
      SmallVector<Value> values;
      auto appendLive = [&](const auto &range) {
        for (Value value : range)
          if (value.getParentBlock() != &function.getBody().front())
            values.push_back(value);
      };
      appendLive(liveness.getLiveIn(target));
      appendLive(implicitLive.lookup(target));
      // Liveness sets are unordered. Stable SSA ordinals keep the evaluation
      // graph and widening independent of hash iteration order.
      llvm::sort(values, [&](Value a, Value b) {
        return ordinals.at(a) < ordinals.at(b);
      });
      values.erase(std::unique(values.begin(), values.end()), values.end());
      for (Value value : values)
        live.emplace_back(value, valueSpan(value));
    }
    DenseMap<Value, unsigned> &targetScope = scopeOf(target, targetContext);
    for (auto [value, span] : live) {
      if (hasSingleVersion(value))
        continue;
      append(valueNodeIn(targetScope, value, target),
             {{0, span, valueNode(value), 0, span, LaneMapping::Identity}});
    }
    for (auto [argument, operand] :
         llvm::zip_equal(target->getArguments(), operands)) {
      auto links = controls(valueSpan(argument));
      links.push_back({0, valueSpan(argument), valueNode(operand), 0,
                       valueSpan(operand), LaneMapping::Identity});
      if (condition)
        links.push_back(valueLink(condition, valueSpan(argument)));
      append(valueNode(argument, target, targetContext), links);
    }
  }
  void expose(Value value, bool isReturn = false) {
    unsigned node = valueNode(value);
    sinks.insert(node);
    if (isReturn)
      finalSinks.insert(node);
  }
  void pure(Operation *op, const DenseMap<Value, Attribute> &constants);
  /// `lane` is the stored value's lane published at `output.low` when exact.
  unsigned publication(Operation *store, Range output, bool exact,
                       uint64_t lane = 0) {
    auto key = std::make_pair(store, currentContext);
    auto [it, inserted] = stores.try_emplace(key, 0);
    if (inserted)
      it->second =
          addNode(valueSpan(ActivationMemoryAnalysis::getStoredValue(store)),
                  currentBlock, store);
    unsigned node = it->second;
    nodes[node]->logical =
        logical.get(ActivationMemoryAnalysis::getStoredValue(store).getType());
    auto links = controls(nodes[node]->width);
    links.push_back({0, nodes[node]->width,
                     valueNode(ActivationMemoryAnalysis::getStoredValue(store)),
                     0,
                     valueSpan(ActivationMemoryAnalysis::getStoredValue(store)),
                     LaneMapping::Identity});
    links.push_back(valueLink(ActivationMemoryAnalysis::getWriteHandle(store),
                              nodes[node]->width));
    append(node, links);
    sinks.insert(node);
    records.push_back({store, node, output, exact, lane});
    return node;
  }
  /// The value a store writes into a private slot: its value, address and
  /// controls, but no design publication.
  unsigned privateStore(sim::SimRefStoreOp store) {
    auto key = std::make_pair(store.getOperation(), currentContext);
    auto [it, inserted] = stores.try_emplace(key, 0);
    if (inserted)
      it->second = addNode(valueSpan(store.getValue()), currentBlock, store);
    unsigned node = it->second;
    nodes[node]->logical = logical.get(store.getValue().getType());
    auto links = controls(nodes[node]->width);
    links.push_back({0, nodes[node]->width, valueNode(store.getValue()), 0,
                     valueSpan(store.getValue()), LaneMapping::Identity});
    links.push_back(valueLink(store.getReference(), nodes[node]->width));
    append(node, links);
    return node;
  }
  LogicalResult solve(
      Ranges &inputs, Ranges &finalInputs, Ranges &finalStateInputs,
      const ReachingMap &finalMemory, ArrayRef<Range> finalWrites,
      DenseMap<Operation *, SmallVector<ActivationMemoryAnalysis::Publication>>
          &publications,
      bool inputsOnly = false) {
    // Keep the final reaching version of each written lane distinct from
    // intermediate publications. A whole-array copy inside an induction loop
    // can expose old lanes early and overwrite them before the activation ends.
    DenseMap<unsigned, Range> finalLanes;
    for (auto range : inputsOnly ? ArrayRef<Range>{} : finalWrites) {
      const ReachingDefinitions *found = finalMemory.find(range.root);
      if (!found)
        return failure();
      unsigned node =
          addNode(range.width, &function.getBody().front(), function);
      append(node, projectLinks(found->links, range.low, range.width));
      finalSinks.insert(node);
      finalLanes.try_emplace(node, range);
    }
    SmallVector<unsigned> representatives = collapseForwarders();
    DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
    auto *flow = solver.load<SparseLaneDataflow>(nodes, representatives);
    if (failed(solver.initializeAndRun(function)))
      return failure();
    visits = flow->getVisitCount();
    RangeSet wideInputs, wideFinalInputs;
    for (unsigned node : sinks) {
      const LaneState &state = flow->getState(node);
      if (state.widened)
        wideInputs.uniteWith(state.wideSources);
      else
        unite(inputs, sources(state.influences));
    }
    unite(inputs, wideInputs.toRanges());
    if (inputsOnly)
      return success();
    for (unsigned node : finalSinks) {
      const LaneState &state = flow->getState(node);
      if (state.widened) {
        wideFinalInputs.uniteWith(state.wideSources);
        continue;
      }
      unite(finalInputs, sources(state.influences));
      // A lane may end with its incoming value only as an unchanged copy of
      // that same lane. Every other influence, including each control that
      // selects between the incoming and a new value, is a state input.
      auto lanes = finalLanes.find(node);
      for (const Influence &influence : state.influences)
        if (lanes == finalLanes.end() || !influence.copy ||
            !(influence.source == Range{lanes->second.root,
                                        lanes->second.low + influence.low,
                                        influence.width}))
          finalStateInputs.push_back(influence.source);
    }
    normalize(finalStateInputs);
    unite(finalInputs, wideFinalInputs.toRanges());
    unite(finalStateInputs, wideFinalInputs.toRanges());
    // Influences are per written root: a store of a collapsed net publishes
    // the same value to every member, each at its own offsets.
    struct Stored {
      Influences relations;
      /// The sources of widened values by the lanes that they are stored to,
      /// as an offset and a width.
      std::map<std::pair<uint64_t, uint64_t>, RangeSet> wide;
      /// The number of relations at which to normalize them again.
      size_t limit = 0;
    };
    DenseMap<std::pair<Operation *, uint64_t>, Stored> stored;
    DenseMap<Operation *, Ranges> written;
    for (const auto &record : records) {
      Stored &output = stored[{record.operation, record.output.root}];
      const LaneState &state = flow->getState(record.node);
      uint64_t lane = record.exact ? record.lane : 0;
      unite(written[record.operation], {record.output});
      if (state.widened) {
        Ranges parts{{0, lane, record.output.width}};
        if (record.exact)
          parts = flow->getLanes(record.node, parts.front());
        for (Range part : parts)
          output.wide[{record.output.low + part.low - lane, part.width}]
              .uniteWith(state.wideSources);
        continue;
      }
      Influences inputs = state.influences;
      if (!record.exact)
        inputs = spread(sources(inputs), record.output.width);
      llvm::append_range(output.relations,
                         project(inputs, lane, record.output.width,
                                 record.output.low));
      // A store in a loop has a record for each iteration. Sorting all earlier
      // relations again for each of them would be quadratic.
      constexpr size_t few = 1024;
      if (output.relations.size() <= few ||
          output.relations.size() >= output.limit) {
        normalize(output.relations);
        output.limit = std::max(few, 2 * output.relations.size());
      }
    }
    for (auto &[key, output] : stored)
      normalize(output.relations);
    for (const auto &[operation, ranges] : written) {
      auto &lanes = publications[operation];
      for (Range output : ranges) {
        const Stored &store = stored.at({operation, output.root});
        SmallVector<uint64_t> bounds{output.low, output.low + output.width};
        auto addBounds = [&](uint64_t low, uint64_t width) {
          uint64_t high = std::min(output.low + output.width, low + width);
          low = std::max(output.low, low);
          if (low < high) {
            bounds.push_back(low);
            bounds.push_back(high);
          }
        };
        for (const auto &influence : store.relations)
          addBounds(influence.low, influence.width);
        for (const auto &[part, from] : store.wide)
          addBounds(part.first, part.second);
        llvm::sort(bounds);
        bounds.erase(std::unique(bounds.begin(), bounds.end()), bounds.end());
        // Hand each influence to the lanes it covers. Projecting all of them
        // onto each lane would be quadratic in the root's lanes.
        SmallVector<Influences> laneInfluences(bounds.size() - 1);
        SmallVector<RangeSet> laneSources(bounds.size() - 1);
        auto forEachLane = [&](uint64_t low, uint64_t width, auto visit) {
          size_t first = llvm::upper_bound(bounds, low) - bounds.begin();
          for (size_t i = first ? first - 1 : 0;
               i + 1 < bounds.size() && bounds[i] < low + width; ++i)
            visit(i);
        };
        for (const auto &influence : store.relations)
          forEachLane(influence.low, influence.width, [&](size_t i) {
            projectInto(laneInfluences[i], influence, bounds[i],
                        bounds[i + 1] - bounds[i], 0);
          });
        for (const auto &[part, from] : store.wide)
          forEachLane(part.first, part.second, [&, &from = from](size_t i) {
            laneSources[i].uniteWith(from);
          });
        for (size_t i = 1; i < bounds.size(); ++i) {
          Range lane{output.root, bounds[i - 1], bounds[i] - bounds[i - 1]};
          const Influences &projected = laneInfluences[i - 1];
          Ranges from = laneSources[i - 1].toRanges();
          std::optional<Range> identity;
          if (from.empty() && projected.size() == 1 &&
              projected.front().identity &&
              projected.front().width == lane.width &&
              projected.front().source.width == lane.width)
            identity = projected.front().source;
          unite(from, sources(projected));
          lanes.push_back({lane, std::move(from), identity});
        }
      }
    }
    return success();
  }

private:
  /// Most nodes are live-in proxies that forward one definition unchanged
  /// along CFG edges, for example through both arms of a diamond. A node whose
  /// only links are full identities of one source, besides its own, and that
  /// adds no seed or lane filter denotes that source's lanes. Map each such
  /// node to a representative whose state it shares, and point every link at
  /// representatives, so the solver anchors only nodes that seed, project or
  /// join lanes. A separately joined copy could only keep exact relations that
  /// a widened source already covers, so sharing is as sound and as precise.
  SmallVector<unsigned> collapseForwarders() {
    SmallVector<unsigned> parent(nodes.size());
    std::iota(parent.begin(), parent.end(), 0u);
    auto find = [&](unsigned id) {
      while (parent[id] != id)
        id = parent[id] = parent[parent[id]];
      return id;
    };
    auto isForward = [](const LaneNode &node, const LaneLink &link) {
      return link.mapping == LaneMapping::Identity && link.copy &&
             link.low == 0 && link.sourceLow == 0 && link.width == node.width &&
             link.sourceWidth == node.width;
    };
    auto forwardedSource =
        [&](const LaneNode &node) -> std::optional<unsigned> {
      if (!node.seed.empty())
        return std::nullopt;
      std::optional<unsigned> source;
      for (const LaneLink &link : node.links) {
        if (!isForward(node, link))
          return std::nullopt;
        unsigned from = find(link.source);
        if (from == node.id)
          continue;
        if (source && *source != from)
          return std::nullopt;
        source = from;
      }
      if (!source)
        return std::nullopt;
      const LaneNode &target = *nodes[*source];
      if (target.width != node.width ||
          !(node.logical.empty() || llvm::equal(node.logical, target.logical)))
        return std::nullopt;
      return source;
    };
    // Links may point forward (loop back edges), so repeat until stable.
    // Only roots are re-parented, onto other roots, so no cycle can form.
    for (bool changed = true; changed;) {
      changed = false;
      for (const auto &node : nodes)
        if (parent[node->id] == node->id)
          if (auto source = forwardedSource(*node)) {
            parent[node->id] = *source;
            changed = true;
          }
    }
    for (unsigned id = 0; id != nodes.size(); ++id)
      parent[id] = find(id);
    for (const auto &node : nodes) {
      if (parent[node->id] != node->id)
        continue;
      bool remapped = false;
      for (LaneLink &link : node->links) {
        remapped |= parent[link.source] != link.source;
        link.source = parent[link.source];
      }
      if (!remapped)
        continue;
      // A full identity of the node itself adds nothing to its join.
      llvm::erase_if(node->links, [&](const LaneLink &link) {
        return link.source == node->id && isForward(*node, link);
      });
      normalize(node->links);
    }
    return parent;
  }
  unsigned addNode(uint64_t width, Block *block, Operation *operation) {
    unsigned id = nodes.size();
    nodes.push_back(std::make_unique<LaneNode>(
        LaneNode{id, width, block, operation, {}, {}, {}}));
    return id;
  }
  struct Record {
    Operation *operation;
    unsigned node;
    Range output;
    bool exact;
    uint64_t lane;
  };
  sim::SimFuncOp function;
  const DenseMap<uint64_t, ArrayRef<Range>> &rootLanes;
  LogicalLanes logical;
  const Liveness &liveness;
  DenseMap<Value, unsigned> ordinals;
  DenseMap<Block *, llvm::SetVector<Block *>> controllers;
  DenseMap<Block *, llvm::SetVector<Value>> implicitLive;
  DenseMap<Block *, SmallVector<std::pair<Value, uint64_t>>> liveIns;
  DenseSet<std::tuple<Block *, ArrayAttr, Block *, ArrayAttr, void *>>
      emittedEdges;
  DenseSet<Block *> singleContextBlocks;
  ArrayAttr emptyContext;
  Block *currentBlock = nullptr;
  ArrayAttr currentContext;
  DenseMap<std::pair<Block *, ArrayAttr>,
           std::unique_ptr<DenseMap<Value, unsigned>>>
      valueScopes;
  DenseMap<Value, unsigned> *currentScope = nullptr;
  DenseMap<uint64_t, unsigned> incoming;
  DenseMap<std::pair<Operation *, ArrayAttr>, unsigned> stores;
  SmallVector<std::unique_ptr<LaneNode>> nodes;
  llvm::SetVector<unsigned> sinks, finalSinks;
  SmallVector<Record> records;
  unsigned visits = 0;
};

void ActivationValueGraph::pure(Operation *op,
                                const DenseMap<Value, Attribute> &constants) {
  auto put = [&](Value result, LaneLinks links) {
    if (!constants.lookup(result))
      append(valueNode(result), links);
  };
  auto slice = [&](Value input, Value result, uint64_t low, uint64_t width,
                   bool copy = true) {
    auto span = sim::getProvenanceSpan(input.getType());
    if (!span || low > *span || width > *span - low ||
        width != valueSpan(result))
      return false;
    put(result, {{0, width, valueNode(input), low, width, LaneMapping::Identity,
                  copy}});
    return true;
  };
  auto insert = [&](Value input, Value replacement, Value result, uint64_t low,
                    uint64_t width) {
    auto span = sim::getProvenanceSpan(input.getType());
    if (!span || *span != valueSpan(result) || low > *span ||
        width > *span - low || width != valueSpan(replacement))
      return false;
    LaneLinks links;
    if (low)
      links.push_back(
          {0, low, valueNode(input), 0, low, LaneMapping::Identity});
    uint64_t end = low + width;
    if (end < *span)
      links.push_back({end, *span - end, valueNode(input), end, *span - end,
                       LaneMapping::Identity});
    links.push_back(
        {low, width, valueNode(replacement), 0, width, LaneMapping::Identity});
    put(result, std::move(links));
    return true;
  };
  auto subelement = [&](Type type, int64_t index) {
    return index >= 0 && uint64_t(index) <= UINT_MAX
               ? sim::getAggregateProvenanceSubelement(type, index)
               : std::optional<std::pair<uint64_t, uint64_t>>{};
  };
  auto arrayElement = [&](Type type, IntegerAttr index) {
    std::optional<std::pair<uint64_t, uint64_t>> result;
    if (!index || !index.getValue().isSignedIntN(64))
      return result;
    int64_t logical = index.getInt();
    TypeSwitch<Type>(type).Case<sim::PackedArrayType, sim::UnpackedArrayType>(
        [&](auto array) {
          int64_t left = array.getLeft(), right = array.getRight();
          if (logical < std::min(left, right) ||
              logical > std::max(left, right))
            return;
          uint64_t ordinal = left <= right ? uint64_t(logical) - uint64_t(left)
                                           : uint64_t(left) - uint64_t(logical);
          if (ordinal <= UINT_MAX)
            result = sim::getAggregateProvenanceSubelement(type, ordinal);
        });
    return result;
  };
  auto invalidArrayIndex = [&](Value index, Type type) {
    auto integer = knownIndex(index, constants);
    if (integer)
      return TypeSwitch<Type, bool>(type)
          .Case<sim::PackedArrayType, sim::UnpackedArrayType>([&](auto array) {
            return !integer.getValue().isSignedIntN(64) ||
                   integer.getInt() <
                       std::min(array.getLeft(), array.getRight()) ||
                   integer.getInt() >
                       std::max(array.getLeft(), array.getRight());
          })
          .Default(false);
    auto planes = dyn_cast_or_null<ArrayAttr>(constants.lookup(index));
    return planes && planes.size() == 2 && isa<IntegerAttr>(planes[1]) &&
           !cast<IntegerAttr>(planes[1]).getValue().isZero();
  };
  if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(op)) {
    auto child = subelement(extract.getInput().getType(), extract.getIndex());
    if (child && slice(extract.getInput(), extract.getResult(), child->first,
                       child->second))
      return;
  } else if (auto update = dyn_cast<sim::SimAggregateInsertOp>(op)) {
    auto child = subelement(update.getInput().getType(), update.getIndex());
    if (child && insert(update.getInput(), update.getReplacement(),
                        update.getResult(), child->first, child->second))
      return;
  } else if (auto extract = dyn_cast<sim::SimArrayDynExtractOp>(op)) {
    if (invalidArrayIndex(extract.getIndex(), extract.getInput().getType())) {
      put(extract.getResult(), {});
      return;
    }
    auto index = knownIndex(extract.getIndex(), constants);
    auto child = arrayElement(extract.getInput().getType(), index);
    if (child && slice(extract.getInput(), extract.getResult(), child->first,
                       child->second))
      return;
  } else if (auto update = dyn_cast<sim::SimArrayDynInsertOp>(op)) {
    if (invalidArrayIndex(update.getIndex(), update.getInput().getType())) {
      put(update.getResult(),
          {{0, valueSpan(update.getResult()), valueNode(update.getInput()), 0,
            valueSpan(update.getInput()), LaneMapping::Identity}});
      return;
    }
    auto index = knownIndex(update.getIndex(), constants);
    auto child = arrayElement(update.getInput().getType(), index);
    if (child && insert(update.getInput(), update.getReplacement(),
                        update.getResult(), child->first, child->second))
      return;
  } else if (isa<sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp,
                 sim::SimLogicFromBitsOp, sim::SimLogicToBitsOp>(op) ||
             (isa<arith::TruncIOp>(op) &&
              cast<arith::TruncIOp>(op).getOverflowFlags() ==
                  arith::IntegerOverflowFlags::none)) {
    // IEEE 1800-2023 6.11.2: a conversion to a two-state type maps X and Z
    // to 0, so its lanes follow the operand but do not copy its value.
    if (slice(op->getOperand(0), op->getResult(0), 0,
              valueSpan(op->getResult(0)),
              /*copy=*/!isa<sim::SimLogicToBitsOp>(op)))
      return;
  } else if (auto extract = dyn_cast<sim::SimLogicExtractOp>(op)) {
    if (slice(extract.getInput(), extract.getResult(), extract.getLowBit(),
              valueSpan(extract.getResult())))
      return;
  } else if (isa<sim::SimLogicDynExtractOp, sim::SimBitsDynExtractOp>(op)) {
    auto index = knownIndex(op->getOperand(1), constants);
    if (index && !index.getValue().isNegative() &&
        index.getValue().getActiveBits() <= 64 &&
        slice(op->getOperand(0), op->getResult(0),
              index.getValue().getZExtValue(), valueSpan(op->getResult(0))))
      return;
  } else if (auto update = dyn_cast<sim::SimLogicInsertOp>(op)) {
    if (insert(update.getInput(), update.getReplacement(), update.getResult(),
               update.getLowBit(), valueSpan(update.getReplacement())))
      return;
  } else if (auto update = dyn_cast<sim::SimBitsDynInsertOp>(op)) {
    // Fixed packed-field writes in integer storage use the dynamic operation
    // with a constant selector. Preserve the same overwrite proof as the
    // four-state insertion above; otherwise old output lanes become false
    // activation inputs and can introduce spurious publication cycles.
    auto index = knownIndex(update.getLowBit(), constants);
    if (index && !index.getValue().isNegative() &&
        index.getValue().getActiveBits() <= 64 &&
        insert(update.getInput(), update.getReplacement(), update.getResult(),
               index.getValue().getZExtValue(),
               valueSpan(update.getReplacement())))
      return;
  } else if (auto extend = dyn_cast<arith::ExtUIOp>(op)) {
    if (isa<IntegerType>(extend.getIn().getType())) {
      uint64_t width = valueSpan(extend.getIn());
      put(extend.getResult(), {{0, width, valueNode(extend.getIn()), 0, width,
                                LaneMapping::Identity}});
      return;
    }
  } else if (isa<arith::ShLIOp, arith::ShRUIOp>(op)) {
    Value input = op->getOperand(0), result = op->getResult(0);
    auto amount = knownIndex(op->getOperand(1), constants);
    bool hasPoisonFlags = isa<arith::ShLIOp>(op)
                              ? cast<arith::ShLIOp>(op).getOverflowFlags() !=
                                    arith::IntegerOverflowFlags::none
                              : cast<arith::ShRUIOp>(op).getIsExact();
    // Overflow/exact promises make discarded bits observable through poison.
    if (!hasPoisonFlags && isa<IntegerType>(input.getType()) && amount &&
        !amount.getValue().isNegative() &&
        amount.getValue().getActiveBits() <= 64) {
      uint64_t width = valueSpan(input);
      uint64_t shift = amount.getValue().getZExtValue();
      // Oversized arith shifts are poison, not zero-filling projections.
      // Keep their conservative fallback along with unproved selectors.
      if (shift < width) {
        uint64_t low = isa<arith::ShLIOp>(op) ? shift : 0;
        uint64_t sourceLow = isa<arith::ShRUIOp>(op) ? shift : 0;
        put(result, {{low, width - shift, valueNode(input), sourceLow,
                      width - shift, LaneMapping::Identity}});
        return;
      }
    }
  } else if (isa<arith::AndIOp, arith::OrIOp, arith::XOrIOp>(op) &&
             isa<IntegerType>(op->getResult(0).getType())) {
    // Integer concatenations and packed projections lower to extension,
    // shifts and bitwise operations. Each bitwise result lane depends only
    // on the corresponding operand lanes, independently of their values.
    // The result is not a copy of any operand: `x ^ -1` inverts every lane.
    uint64_t width = valueSpan(op->getResult(0));
    LaneLinks links;
    for (Value operand : op->getOperands())
      links.push_back({0, width, valueNode(operand), 0, width,
                       LaneMapping::Identity, /*copy=*/false});
    put(op->getResult(0), std::move(links));
    return;
  }
  for (Value result : op->getResults()) {
    LaneLinks links;
    for (Value operand : op->getOperands())
      links.push_back(valueLink(operand, valueSpan(result)));
    put(result, std::move(links));
  }
}

/// Forward may-alias fact for a container handle SSA value or allocation site.
/// Tracks canonical design storage ranges that a handle may alias (via loads or
/// publications) and private allocation sites from which it may originate.
struct ContainerAlias {
  RangeSet targets;
  SmallVector<Operation *, 2> allocs;
  bool unknown = false;

  static ContainerAlias makeUnknown() {
    ContainerAlias alias;
    alias.unknown = true;
    return alias;
  }
  static ContainerAlias fromAlloc(Operation *alloc) {
    ContainerAlias alias;
    alias.allocs.push_back(alloc);
    return alias;
  }
  bool insertAlloc(Operation *alloc) {
    if (unknown || llvm::is_contained(allocs, alloc))
      return false;
    allocs.push_back(alloc);
    return true;
  }
  bool join(const ContainerAlias &other) {
    if (unknown)
      return false;
    if (other.unknown) {
      unknown = true;
      targets.clear();
      allocs.clear();
      return true;
    }
    bool changed = targets.uniteWith(other.targets);
    for (Operation *alloc : other.allocs)
      changed |= insertAlloc(alloc);
    return changed;
  }
};

static bool isContainerType(Type type) {
  return isa<sim::QueueType, sim::DynamicArrayType, sim::AssocArrayType>(type);
}

struct Memory {
  DenseMap<Value, Attribute> constants;
  HandleFacts references;
  ReachingMap reaching;
  RangeSet assigned, exposed, written, repeated;
  ElementKeySet elementWritten, elementRepeated;
  DenseMap<Value, ContainerAlias> containerAliases;
  DenseMap<Operation *, ContainerAlias> publishedAllocs;
  /// Joins `other` into this state in place. Returns whether any fact
  /// changed, which is exactly when the joined state differs from the old one.
  bool join(const Memory &other) {
    bool changed = false;
    SmallVector<Value> forget;
    for (auto [value, constant] : constants)
      if (other.constants.lookup(value) != constant)
        forget.push_back(value);
    for (Value value : forget)
      constants.erase(value);
    changed |= !forget.empty();
    forget.clear();
    for (auto &[value, reference] : references) {
      auto found = other.references.find(value);
      if (found == other.references.end() || !(reference == found->second))
        forget.push_back(value);
    }
    // Losing an exact reference falls back to the shared sparse may facts.
    for (Value value : forget)
      references.erase(value);
    changed |= !forget.empty();
    // Only definition links are carried here; sparse SSA lattices are not.
    changed |= reaching.join(other.reaching);
    changed |= assigned.intersectWith(other.assigned);
    changed |= exposed.uniteWith(other.exposed);
    changed |= written.uniteWith(other.written);
    changed |= repeated.uniteWith(other.repeated);
    changed |= elementWritten.uniteWith(other.elementWritten);
    changed |= elementRepeated.uniteWith(other.elementRepeated);
    for (const auto &[value, alias] : other.containerAliases) {
      auto [it, inserted] = containerAliases.try_emplace(value, alias);
      if (inserted)
        changed = true;
      else
        changed |= it->second.join(alias);
    }
    for (const auto &[alloc, alias] : other.publishedAllocs) {
      auto [it, inserted] = publishedAllocs.try_emplace(alloc, alias);
      if (inserted)
        changed = true;
      else
        changed |= it->second.join(alias);
    }
    return changed;
  }
};
/// The blocks whose entry state changed, in program order. A block runs only
/// when no earlier one waits. In the order of arrival, a block where many
/// branches meet runs once for each of them, and each run repeats all blocks
/// after it, so the visits multiply with every such block.
struct BlockWorklist {
  ProgramPoint *point;
  DataFlowAnalysis *analysis;
  SmallVector<Block *> blocks;
  std::set<unsigned> pending;

  void enqueue(unsigned position, DataFlowSolver *solver) {
    bool wasEmpty = pending.empty();
    pending.insert(position);
    if (wasEmpty)
      solver->enqueue({point, analysis});
  }
};
class MemoryState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  BlockWorklist *worklist = nullptr;
  unsigned position = 0;
  llvm::MapVector<ArrayAttr, Memory> rows;
  llvm::SetVector<ArrayAttr> pending;
  ChangeResult join(ArrayAttr context, Memory &&incoming) {
    // try_emplace leaves `incoming` intact when the row already exists.
    auto [found, inserted] = rows.try_emplace(context, std::move(incoming));
    if (!inserted && !found->second.join(incoming))
      return ChangeResult::NoChange;
    pending.insert(context);
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override {
    os << "activation partitions=" << rows.size();
  }

protected:
  void onUpdate(DataFlowSolver *solver) const override {
    AnalysisState::onUpdate(solver);
    worklist->enqueue(position, solver);
  }
};
/// A finite, read-only call closure. Formal ranges remain relative to the
/// formal until each call site maps them to its actual handle. Local slots
/// belong to the callee and do not escape. A recursion sentinel rejects cycles.
struct ReadOnlyCallSummary {
  bool valid = false;
  SmallVector<HandleFact> reads;
};
std::optional<HandleFact> mapCallRead(const HandleFact &read,
                                      const HandleFact &actual) {
  if (!actual.width || actual.low > actual.rootWidth ||
      actual.width > actual.rootWidth - actual.low || !read.width ||
      read.low > read.rootWidth || read.width > read.rootWidth - read.low)
    return std::nullopt;
  HandleFact mapped = actual;
  if (actual.dynamic || actual.width != read.rootWidth)
    mapped.dynamic = true;
  else {
    mapped.low += read.low;
    mapped.width = read.width;
    mapped.dynamic = read.dynamic;
  }
  return mapped;
}
/// Only bytecode releases a private slot, which native code keeps on its
/// stack: the release ends the slot and touches no design state.
bool isBytecodeSlotRelease(Operation *op) {
  return isa<sim::SimRefReleaseOwnerOp>(op) &&
         native::has<native::BytecodeOwnerRelease>(op);
}
ReadOnlyCallSummary
summarizeReadOnlyCall(sim::SimFuncOp function, Operation *symbols,
                      SymbolTableCollection &symbolTables,
                      const HandleDataflowAnalysis &provenance,
                      DenseMap<Operation *, ReadOnlyCallSummary> &cache) {
  auto [found, inserted] = cache.try_emplace(function);
  if (!inserted)
    return found->second;
  if (!function || function.isExternal() ||
      !hasFiniteControlFlow(function.getBody()))
    return {};
  auto handleResult = provenance.analyze(function);
  const auto &handles = handleResult.facts;
  ReadOnlyCallSummary summary;
  summary.valid = true;
  auto add = [&](HandleFact fact) {
    if (fact.resource == schedule::ComputeResourceKind::Local)
      return;
    if ((fact.resource != schedule::ComputeResourceKind::Storage &&
         fact.resource != schedule::ComputeResourceKind::Net) ||
        (!fact.descriptor && !fact.formal) || !fact.width ||
        fact.low > fact.rootWidth || fact.width > fact.rootWidth - fact.low) {
      summary.valid = false;
      return;
    }
    if (!llvm::is_contained(summary.reads, fact))
      summary.reads.push_back(fact);
  };
  function.walk([&](Operation *op) {
    if (!summary.valid || op == function.getOperation() ||
        !handleResult.isExecutable(op->getBlock()) ||
        isa<sim::SimReturnOp, cf::BranchOp, cf::CondBranchOp, cf::SwitchOp>(op))
      return;
    if (op->getNumRegions()) {
      summary.valid = false;
      return;
    }
    if (auto alloc = dyn_cast<sim::SimRefAllocOp>(op))
      summary.valid = isPlainValueType(alloc.getType().getElementType());
    else if (isBytecodeSlotRelease(op))
      return;
    else if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op)) {
      auto fact = handles.find(op->getOperand(0));
      if (fact == handles.end())
        summary.valid = false;
      else
        add(fact->second);
    } else if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
      summary.valid = isLocalSlotReference(store.getReference());
    else if (auto call = dyn_cast<sim::SimCallOp>(op)) {
      auto nested = summarizeReadOnlyCall(
          symbolTables.lookupNearestSymbolFrom<sim::SimFuncOp>(
              symbols, call.getCalleeAttr()),
          symbols, symbolTables, provenance, cache);
      summary.valid = nested.valid;
      for (const auto &read : nested.reads) {
        if (read.descriptor) {
          add(read);
          continue;
        }
        auto actual = *read.formal < call.getNumOperands()
                          ? handles.find(call.getOperand(*read.formal))
                          : handles.end();
        auto mapped = actual != handles.end()
                          ? mapCallRead(read, actual->second)
                          : std::nullopt;
        if (!mapped)
          summary.valid = false;
        else
          add(*mapped);
      }
    } else
      summary.valid = isMemoryEffectFree(op);
  });
  cache[function] = summary;
  return summary;
}

class ActivationDataflow final : public DataFlowAnalysis {
public:
  ActivationDataflow(DataFlowSolver &solver, sim::SimFuncOp function,
                     const HandleDataflowResult &handleResult,
                     const HandleDataflowAnalysis &provenance,
                     unsigned maximumPartitions, ActivationValueGraph *values,
                     Operation *symbols,
                     ActivationMemoryAnalysis::DependencyMode mode,
                     ValueLiveness &liveness)
      : DataFlowAnalysis(solver), function(function), liveness(liveness),
        handleResult(handleResult), handles(handleResult.facts),
        provenance(provenance), maximumPartitions(maximumPartitions),
        values(values), symbols(symbols),
        inputsOnly(mode == ActivationMemoryAnalysis::DependencyMode::Inputs),
        orderingOnly(
            mode == ActivationMemoryAnalysis::DependencyMode::OrderingAccesses),
        loops(analyzeActivationBoundedLoops(function.getBody())) {
    // A fused activation can contain hundreds of proven loops. Index loop
    // membership and latch conditions once so each CFG edge only touches the
    // loops that contain its target.
    for (auto [index, loop] : llvm::enumerate(loops)) {
      for (Block *member : loop.blocks)
        blockLoops[member].push_back(index);
      loopConditions[loop.condition.getOperation()].push_back(index);
    }
    // A dependent loop can begin on a break path, outside the natural loop
    // that computed its initializer or bound. Preserve live control operands
    // across intervening blocks, including landing blocks inserted by
    // activation slicing. Otherwise different outer iterations merge before the
    // inner header and erase the exact initializer. Track the expression's
    // operands too, so moving a pure calculation across an edge has the same
    // result.
    llvm::SetVector<Value> controlValues;
    for (const auto &loop : loops) {
      if (loop.initValue)
        controlValues.insert(loop.initValue);
      if (loop.limitValue)
        controlValues.insert(loop.limitValue);
    }
    for (unsigned i = 0; i < controlValues.size(); ++i)
      if (Operation *op = controlValues[i].getDefiningOp())
        if (isMemoryEffectFree(op))
          controlValues.insert(op->operand_begin(), op->operand_end());
    if (!controlValues.empty()) {
      for (Block &block : function.getBody())
        for (Value value : controlValues)
          if (liveness.isLiveIn(value, &block))
            liveControlValues[&block].push_back(value);
    }
    if (values) {
      DenseSet<Block *> singleContext;
      for (Block &block : function.getBody())
        if (!blockLoops.count(&block) && !liveControlValues.count(&block))
          singleContext.insert(&block);
      values->setSingleContextBlocks(std::move(singleContext));
    }
  }
  LogicalResult initialize(Operation *) override {
    // Ordinary loops use the finite constant/must-definition lattice. Proven
    // induction loops additionally retain iteration correlations in separate
    // partitions. No termination claim is needed to describe memory on paths
    // that reach the next suspension; scheduling keeps the loop itself intact.
    Block *entry = &function.getBody().front();
    worklist = {getProgramPointBefore(entry), this, orderBlocks(entry), {}};
    for (auto [position, block] : llvm::enumerate(worklist.blocks)) {
      auto *state = getOrCreate<MemoryState>(getProgramPointBefore(block));
      state->worklist = &worklist;
      state->position = position;
    }
    Memory initial;
    return propagate(entry, initial);
  }
  LogicalResult visit(ProgramPoint *) override {
    while (!worklist.pending.empty()) {
      unsigned position = *worklist.pending.begin();
      worklist.pending.erase(worklist.pending.begin());
      ++blockVisits;
      if (failed(visitBlock(worklist.blocks[position])))
        return failure();
    }
    return success();
  }
  std::optional<Memory> exit;
  DenseMap<Operation *, Ranges> reads, writes;
  DenseMap<Operation *, SmallVector<ElementKey>> elementWrites;
  DenseSet<uint64_t> containerWriteRoots;
  DenseSet<Operation *> privateReads;
  unsigned partitions = 0;
  unsigned blockVisits = 0;
  /// A private slot whose lanes reaching values cannot follow.
  bool untrackedLocalSlots = false;
  /// An access through a reference merged from several roots.
  bool ambiguousReferences = false;
  bool mixedPrivateWrites = false;
  Operation *unsupported = nullptr;
  DenseMap<Operation *, uint64_t> localRoots;

private:
  /// The blocks in reverse post-order. The search enters the successors in
  /// fewer loops first, which places the blocks of a loop before those after
  /// it, so that all iterations are known when the first of these runs.
  SmallVector<Block *> orderBlocks(Block *entry) const {
    auto depth = [&](Block *block) {
      auto found = blockLoops.find(block);
      return found == blockLoops.end() ? size_t{0} : found->second.size();
    };
    auto successors = [&](Block *block) {
      SmallVector<Block *> blocks(block->getSuccessors());
      llvm::stable_sort(
          blocks, [&](Block *a, Block *b) { return depth(a) < depth(b); });
      return blocks;
    };
    struct Frame {
      Block *block;
      SmallVector<Block *> successors;
      unsigned next = 0;
    };
    SmallVector<Block *> order;
    DenseSet<Block *> seen{entry};
    SmallVector<Frame, 0> stack;
    stack.push_back({entry, successors(entry)});
    while (!stack.empty()) {
      Frame &frame = stack.back();
      if (frame.next == frame.successors.size()) {
        order.push_back(frame.block);
        stack.pop_back();
        continue;
      }
      Block *successor = frame.successors[frame.next++];
      if (seen.insert(successor).second)
        stack.push_back({successor, successors(successor)});
    }
    std::reverse(order.begin(), order.end());
    return order;
  }
  LogicalResult visitBlock(Block *block) {
    // A new induction partition invalidates only that row. Revisiting every
    // earlier iteration on each worklist notification makes a finite loop
    // quadratic in its trip count. Snapshot changed rows before transfer,
    // since a backedge can enqueue another row while this block is visited.
    auto *input = getOrCreate<MemoryState>(getProgramPointBefore(block));
    SmallVector<std::pair<ArrayAttr, Memory>, 0> rows;
    for (ArrayAttr context : input->pending)
      rows.emplace_back(context, input->rows.at(context));
    input->pending.clear();
    for (auto &[context, incoming] : rows) {
      if (values)
        values->enter(block, context);
      Memory state = std::move(incoming);
      for (Operation &op : block->without_terminator())
        if (failed(transfer(&op, state))) {
          if (!unsupported)
            unsupported = &op;
          return failure();
        }
      Operation *term = block->getTerminator();
      if (values) {
        if (auto branch = dyn_cast<cf::CondBranchOp>(term))
          values->expose(branch.getCondition());
        else if (auto branch = dyn_cast<cf::SwitchOp>(term))
          values->expose(branch.getFlag());
        else if (isa<sim::SimReturnOp>(term))
          for (Value operand : term->getOperands())
            values->expose(operand, /*isReturn=*/true);
      }
      if (sim::isSuspensionOp(term) || isa<sim::SimReturnOp>(term)) {
        if (!exit)
          exit = state;
        else
          exit->join(state);
        continue;
      }
      if (auto branch = dyn_cast<cf::BranchOp>(term)) {
        if (failed(branchTo(branch.getDest(), branch.getDestOperands(), state)))
          return failure();
      } else if (auto branch = dyn_cast<cf::CondBranchOp>(term)) {
        auto condition = dyn_cast_or_null<IntegerAttr>(
            state.constants.lookup(branch.getCondition()));
        // Reuse the validated fixed-width test, including a known four-state
        // parameter bound. This is exactly the recognizer's continuation test.
        for (unsigned index : loopConditions.lookup(branch.getOperation()))
          if (const auto &loop = loops[index]; true) {
            auto iv = knownIndex(loop.induction, state.constants);
            if (!iv)
              return failure();
            auto bound = loop.limitValue
                             ? dyn_cast_or_null<IntegerAttr>(
                                   state.constants.lookup(loop.limitValue))
                             : IntegerAttr::get(
                                   IntegerType::get(function.getContext(),
                                                    loop.limit.getBitWidth()),
                                   loop.limit);
            // A contextual outer induction gives the exact bound. If it is
            // unavailable, both edges remain feasible until the conservative
            // envelope itself rules out another iteration.
            if (bound || !arith::applyCmpPredicate(loop.predicate,
                                                   iv.getValue(), loop.limit))
              condition =
                  IntegerAttr::get(IntegerType::get(function.getContext(), 1),
                                   bound && arith::applyCmpPredicate(
                                                loop.predicate, iv.getValue(),
                                                bound.getValue()));
          }
        if ((!condition || !condition.getValue().isZero()) &&
            failed(branchTo(branch.getTrueDest(), branch.getTrueDestOperands(),
                            state, branch.getCondition())))
          return failure();
        if ((!condition || condition.getValue().isZero()) &&
            failed(branchTo(branch.getFalseDest(),
                            branch.getFalseDestOperands(), state,
                            branch.getCondition())))
          return failure();
      } else if (auto branch = dyn_cast<cf::SwitchOp>(term)) {
        auto condition = dyn_cast_or_null<IntegerAttr>(
            state.constants.lookup(branch.getFlag()));
        bool matched = false;
        if (branch.getCaseValues())
          for (auto [i, value] :
               llvm::enumerate(branch.getCaseValues()->getValues<APInt>())) {
            if (condition && condition.getValue() != value)
              continue;
            matched = true;
            if (failed(branchTo(branch.getCaseDestinations()[i],
                                branch.getCaseOperands(i), state,
                                branch.getFlag())))
              return failure();
          }
        if ((!condition || !matched) &&
            failed(branchTo(branch.getDefaultDestination(),
                            branch.getDefaultOperands(), state,
                            branch.getFlag())))
          return failure();
      } else
        return failure();
    }
    return success();
  }
  std::optional<HandleFact> reference(Value value, const Memory &state) const {
    auto known = state.references.find(value);
    if (known != state.references.end())
      return known->second;
    auto may = handles.find(value);
    if (may == handles.end())
      return std::nullopt;
    return may->second;
  }
  LogicalResult propagate(Block *block, Memory state,
                          std::optional<ValueRange> operands = std::nullopt,
                          Value condition = {}) {
    if (!handleResult.isExecutable(block))
      return success();
    // The key holds one induction value per loop containing the block, then
    // the live control values. Rows are only compared within one block, whose
    // loop membership is fixed.
    SmallVector<Attribute> key;
    for (unsigned index : blockLoops.lookup(block)) {
      Attribute value = knownIndex(loops[index].induction, state.constants);
      if (!isa_and_nonnull<IntegerAttr>(value))
        return failure();
      key.push_back(value);
    }
    for (Value operand : liveControlValues.lookup(block)) {
      Attribute value = state.constants.lookup(operand);
      key.push_back(value ? value : UnitAttr::get(function.getContext()));
    }
    auto context = ArrayAttr::get(function.getContext(), key);
    if (values && operands)
      values->edge(block, context, *operands, condition);
    auto *target = getOrCreate<MemoryState>(getProgramPointBefore(block));
    if (!target->rows.contains(context) && ++partitions > maximumPartitions)
      return failure();
    propagateIfChanged(target, target->join(context, std::move(state)));
    return success();
  }
  LogicalResult branchTo(Block *target, ValueRange values, Memory state,
                         Value condition = {}) {
    SmallVector<Attribute> constants;
    SmallVector<std::optional<HandleFact>> references;
    SmallVector<std::optional<ContainerAlias>> aliases;
    for (Value value : values) {
      constants.push_back(state.constants.lookup(value));
      references.push_back(reference(value, state));
      if (orderingOnly && isContainerType(value.getType()))
        aliases.push_back(lookupContainerAlias(value, state));
      else
        aliases.push_back(std::nullopt);
    }
    for (auto [index, argument] : llvm::enumerate(target->getArguments())) {
      state.constants.erase(argument);
      state.references.erase(argument);
      state.containerAliases.erase(argument);
      if (constants[index])
        state.constants[argument] = constants[index];
      if (references[index])
        state.references[argument] = *references[index];
      if (aliases[index])
        state.containerAliases[argument] = *aliases[index];
    }
    // Context-specific facts only need to cross edges where their SSA value
    // is live. Carrying every earlier loop's constants and projected handles
    // through a large fused activation makes the dense state quadratic in
    // body size. Static handle facts already live in the immutable summary.
    DenseSet<Value> induction;
    for (unsigned index : blockLoops.lookup(target)) {
      const auto &loop = loops[index];
      induction.insert(loop.induction);
      if (loop.initValue)
        induction.insert(loop.initValue);
      if (loop.limitValue)
        induction.insert(loop.limitValue);
    }
    auto needed = [&](Value value) {
      auto argument = dyn_cast<BlockArgument>(value);
      return (argument && argument.getOwner() == target) ||
             liveness.isLiveIn(value, target) || induction.contains(value);
    };
    state.constants.remove_if([&](const auto &entry) {
      return !needed(entry.first);
    });
    state.references.remove_if([&](const auto &entry) {
      auto known = handles.find(entry.first);
      return !needed(entry.first) ||
             (known != handles.end() && known->second == entry.second);
    });
    if (orderingOnly)
      state.containerAliases.remove_if(
          [&](const auto &entry) { return !needed(entry.first); });
    return propagate(target, std::move(state), values, condition);
  }
  void foldConstants(Operation *op, Memory &state) {
    for (Value value : op->getResults())
      state.constants.erase(value);
    if (!isMemoryEffectFree(op))
      return;
    // Packed wrappers preserve the two constant planes, even though their
    // result is not a scalar IntegerType/LogicType accepted by fold hooks.
    if (isa<sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp>(op)) {
      if (Attribute value = state.constants.lookup(op->getOperand(0)))
        state.constants[op->getResult(0)] = value;
      return;
    }
    if (!llvm::any_of(op->getResultTypes(), [](Type t) {
          return isa<IntegerType, sim::LogicType>(t);
        }))
      return;
    SmallVector<Attribute> operands;
    for (Value operand : op->getOperands()) {
      Attribute value = state.constants.lookup(operand);
      if (!value)
        return;
      operands.push_back(value);
    }
    // Dialect fold hooks may fold in place. A disposable operation keeps this
    // analysis read-only and gives each partition an independent fold query.
    Operation *copy = op->cloneWithoutRegions();
    SmallVector<OpFoldResult> folded;
    if (succeeded(copy->fold(operands, folded)) &&
        folded.size() == op->getNumResults())
      for (auto [result, fold] : llvm::zip_equal(op->getResults(), folded)) {
        Attribute value = dyn_cast<Attribute>(fold);
        if (auto forwarded = dyn_cast<Value>(fold))
          value = state.constants.lookup(forwarded);
        if (value)
          state.constants[result] = value;
      }
    copy->destroy();
  }
  /// Bit offset of a projection within its parent reference, when constant.
  std::optional<uint64_t> projectionOffset(Operation *op,
                                           const Memory &state) const {
    if (auto extract = dyn_cast<sim::SimNetExtractOp>(op))
      return extract.getLowBit();
    auto parentType = dyn_cast<sim::RefType>(op->getOperand(0).getType());
    if (!parentType)
      return std::nullopt;
    std::optional<uint64_t> offset;
    if (auto element = dyn_cast<sim::SimRefArrayElementOp>(op)) {
      auto index = knownIndex(element->getOperand(1), state.constants);
      if (!index || !index.getValue().isSignedIntN(64))
        return std::nullopt;
      int64_t logical = index.getInt();
      Type aggregate = parentType.getElementType();
      auto ordinal = [&](auto type) -> std::optional<uint64_t> {
        int64_t left = type.getLeft(), right = type.getRight();
        if (logical < std::min(left, right) || logical > std::max(left, right))
          return std::nullopt;
        return left <= right ? uint64_t(logical) - uint64_t(left)
                             : uint64_t(left) - uint64_t(logical);
      };
      auto selected =
          TypeSwitch<Type, std::optional<uint64_t>>(aggregate)
              .Case<sim::PackedArrayType, sim::UnpackedArrayType>(ordinal)
              .Default(std::nullopt);
      if (selected && *selected <= UINT_MAX)
        if (auto child =
                sim::getAggregateProvenanceSubelement(aggregate, *selected))
          offset = child->first;
    } else if (auto extract = dyn_cast<sim::SimRefExtractOp>(op))
      offset = extract.getLowBit();
    else if (isa<sim::SimRefDynExtractOp>(op)) {
      auto index = knownIndex(op->getOperand(1), state.constants);
      if (index && !index.getValue().isNegative() &&
          index.getValue().getActiveBits() <= 64)
        offset = index.getValue().getZExtValue();
    } else if (auto element = dyn_cast<sim::SimRefSubelementOp>(op)) {
      Type type = parentType.getElementType();
      offset = 0;
      for (int64_t index : element.getIndices()) {
        auto child = index >= 0 && uint64_t(index) <= UINT_MAX
                         ? sim::getAggregateProvenanceSubelement(type, index)
                         : std::nullopt;
        if (!child || child->first > UINT64_MAX - *offset)
          return std::nullopt;
        *offset += child->first;
        type = sim::getAggregateElementType(type, index);
      }
    }
    return offset;
  }
  /// Apply one projection to an exact parent fact; a projection that cannot
  /// be resolved keeps the parent's range as a dynamic selection.
  HandleFact projectFact(Operation *op, HandleFact parent,
                         const Memory &state) const {
    auto parentSpan = sim::getProvenanceSpan(op->getOperand(0).getType());
    auto span = sim::getProvenanceSpan(op->getResult(0).getType());
    auto offset = projectionOffset(op, state);
    if (parent.dynamic || !parentSpan || parent.width != *parentSpan ||
        !offset || !span || *offset > *parentSpan ||
        *span > *parentSpan - *offset) {
      parent.dynamic = true;
      return parent;
    }
    parent.low += *offset;
    parent.width = *span;
    return parent;
  }
  void projectReference(Operation *op, Memory &state) {
    for (Value value : op->getResults())
      state.references.erase(value);
    if (op->getNumResults() != 1 ||
        !isa<sim::RefType, sim::NetType>(op->getResult(0).getType()))
      return;
    if (op->getNumOperands() == 0)
      return;
    auto parent = reference(op->getOperand(0), state);
    if (!parent || parent->dynamic)
      return;
    HandleFact projected = projectFact(op, *parent, state);
    if (!projected.dynamic)
      state.references[op->getResult(0)] = projected;
  }
  /// Design roots a reference may select. A reference merged by a select or
  /// at a CFG join resolves through every incoming reference, and projections
  /// apply to each candidate.
  SmallVector<HandleFact> candidates(Value value, const Memory &state) const {
    SmallVector<HandleFact> result;
    DenseSet<Value> visiting;
    if (!collectCandidates(value, state, visiting, result))
      return {};
    return result;
  }
  bool collectCandidates(Value value, const Memory &state,
                         DenseSet<Value> &visiting,
                         SmallVectorImpl<HandleFact> &result) const {
    auto canonical = [](const std::optional<HandleFact> &fact) {
      return fact && fact->descriptor &&
             ActivationMemoryAnalysis::getRoot(fact->resource,
                                               *fact->descriptor) &&
             fact->width && fact->low <= fact->rootWidth &&
             fact->width <= fact->rootWidth - fact->low;
    };
    auto add = [&](const HandleFact &fact) {
      if (!llvm::is_contained(result, fact))
        result.push_back(fact);
      return true;
    };
    if (auto fact = reference(value, state)) {
      if (canonical(fact))
        return add(*fact);
      if (fact->resource == schedule::ComputeResourceKind::Local) {
        auto slot = localRoots.find(getLocalSlot(value));
        if (slot != localRoots.end() && fact->width &&
            fact->low <= fact->rootWidth &&
            fact->width <= fact->rootWidth - fact->low) {
          fact->descriptor = slot->second;
          return add(*fact);
        }
      }
    }
    // A cyclic phi adds no root of its own.
    if (!visiting.insert(value).second)
      return true;
    if (Operation *definition = value.getDefiningOp()) {
      if (auto select = dyn_cast<SelectLikeOpInterface>(definition))
        return collectCandidates(select.getTrueValue(), state, visiting,
                                 result) &&
               collectCandidates(select.getFalseValue(), state, visiting,
                                 result);
      // Aggressive CFG simplification can select net handles before taking a
      // common slice. Project every candidate, just as for selected storage
      // views; this describes reads of resolved state, not permission to move
      // drives.
      if (!isa<sim::SimRefExtractOp, sim::SimNetExtractOp,
               sim::SimRefDynExtractOp,
               sim::SimRefArrayElementOp, sim::SimRefSubelementOp>(definition))
        return false;
      SmallVector<HandleFact> parents;
      if (!collectCandidates(definition->getOperand(0), state, visiting,
                             parents))
        return false;
      for (const auto &parent : parents)
        add(projectFact(definition, parent, state));
      return true;
    }
    auto argument = cast<BlockArgument>(value);
    Block *block = argument.getOwner();
    if (block->isEntryBlock())
      return false;
    for (auto it = block->pred_begin(); it != block->pred_end(); ++it) {
      auto branch = dyn_cast<BranchOpInterface>((*it)->getTerminator());
      if (!branch)
        return false;
      Value incoming = branch.getSuccessorOperands(it.getSuccessorIndex())
                           .getForwardedOperands()[argument.getArgNumber()];
      if (incoming == argument)
        continue;
      auto found = handles.find(incoming);
      if (found != handles.end() && canonical(found->second)) {
        add(found->second);
        continue;
      }
      if (!collectCandidates(incoming, state, visiting, result))
        return false;
    }
    return true;
  }
  ReachingDefinitions incomingCell(uint64_t root, const HandleFact &fact,
                                   const Memory &state) {
    ReachingDefinitions cell{
        fact.rootWidth, values->incomingNode(root, fact.rootWidth), {}};
    // Inputs mode needs a union over every publication and control decision.
    // Every canonical store is already a sink, so its input dependencies are
    // included without carrying its definition through all later CFG blocks.
    // Reads of definitely written lanes add no new incoming dependency.
    // Private scratch still uses reaching definitions because its stores are
    // not publications. Partial and conditional writes retain exposed lanes.
    for (auto range :
         state.assigned.subtractFrom({{root, fact.low, fact.width}}))
      cell.links.push_back({range.low, range.width, cell.incoming, range.low,
                            range.width, LaneMapping::Identity});
    return cell;
  }
  LogicalResult transfer(Operation *op, Memory &state) {
    if (op->getNumRegions())
      return failure();
    foldConstants(op, state);
    projectReference(op, state);
    Operation *load =
        isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op) ? op : nullptr;
    Operation *store =
        isa<sim::SimRefStoreOp, sim::SimDriverDriveOp>(op) ? op : nullptr;
    if (auto call = dyn_cast<sim::SimCallOp>(op)) {
      if (!symbols)
        return failure();
      auto summary = summarizeReadOnlyCall(
          symbolTables.lookupNearestSymbolFrom<sim::SimFuncOp>(
              symbols, call.getCalleeAttr()),
          symbols, symbolTables, provenance, callSummaries);
      if (!summary.valid)
        return failure();
      if (values)
        values->pure(op, state.constants);
      for (auto read : summary.reads) {
        Value actualValue;
        if (!read.descriptor) {
          if (!read.formal || *read.formal >= call.getNumOperands())
            return failure();
          actualValue = call.getOperand(*read.formal);
          auto actual = reference(actualValue, state);
          auto mapped = actual ? mapCallRead(read, *actual) : std::nullopt;
          if (!mapped)
            return failure();
          read = *mapped;
        }
        std::optional<uint64_t> root;
        if (read.resource == schedule::ComputeResourceKind::Local) {
          auto slot = localRoots.find(getLocalSlot(actualValue));
          if (values && slot == localRoots.end())
            return failure();
          if (!values)
            continue;
          root = slot->second;
        } else {
          root = read.descriptor ? ActivationMemoryAnalysis::getRoot(
                                       read.resource, *read.descriptor)
                                 : std::nullopt;
          if (!root)
            return failure();
          Ranges access{{*root, read.low, read.width}};
          unite(reads[op], access);
          state.exposed.unite(state.assigned.subtractFrom(access));
        }
        if (!values)
          continue;
        ReachingDefinitions incoming;
        const ReachingDefinitions *cell;
        if (inputsOnly &&
            read.resource != schedule::ComputeResourceKind::Local) {
          incoming = incomingCell(*root, read, state);
          cell = &incoming;
        } else {
          cell = &trackedCell(state, *root, read.rootWidth);
        }
        auto links = projectLinks(cell->links, read.low, read.width);
        for (Value result : call.getResults()) {
          auto dependencies = links;
          for (auto &link : dependencies) {
            link.low = 0;
            link.width = valueSpan(result);
            link.mapping = LaneMapping::AllToAll;
          }
          values->append(values->valueNode(result), dependencies);
        }
      }
      return success();
    }
    if (auto alloc = dyn_cast<sim::SimRefAllocOp>(op)) {
      // A fresh private slot; its accesses are not design reads or writes.
      // Reaching values follow it as a pseudo-root seeded by its initializer.
      if (!isPlainValueType(alloc.getType().getElementType()))
        return failure();
      auto [root, inserted] = localRoots.try_emplace(
          alloc, (uint64_t{1} << 63) | localRoots.size());
      if (values) {
        auto span = sim::getProvenanceSpan(alloc.getType());
        if (!span) {
          untrackedLocalSlots = true;
          return success();
        }
        ReachingDefinitions cell{
            *span, values->valueNode(alloc.getInitialValue()), {}};
        cell.links.push_back(cell.identity());
        state.reaching.set(root->second, std::move(cell));
      }
      return success();
    }
    if (isBytecodeSlotRelease(op))
      return success();
    if (!load && !store) {
      // These operations can affect the transcript, status and coverage.
      // Their operands have already been evaluated, and none of them can
      // run another process or read HDL storage by reference. Preserve the
      // executor and all its effects when using this ordering-only footprint
      // so procedural reports retain statement order (IEEE 1800-2023 4.6(a)).
      if (orderingOnly) {
        // Container reads, queries, and notification helpers do not write
        // element values; the load of the container variable supplies the
        // storage access (IEEE 1800-2023 9.2.2.2.1).
        if (isa<sim::SimContainerReadOp, sim::SimAssocReadOp,
                sim::SimAssocTryReadOp, sim::SimContainerSizeOp,
                sim::SimContainerEqualOp, sim::SimAssocExistsOp,
                sim::SimAssocHasDefaultOp, sim::SimAssocTraverseOp,
                sim::SimContainerExportFixedOp,
                sim::SimContainerExportBitstreamOp, sim::SimContainerEpochOp,
                sim::SimContainerNotifyOwnerOp>(op)) {
          for (Value res : op->getResults())
            if (isContainerType(res.getType()))
              state.containerAliases[res] = ContainerAlias::makeUnknown();
          return success();
        }
        if (isa<sim::SimContainerCreateOp, sim::SimContainerCreateLikeOp,
                sim::SimAssocCreateOp>(op)) {
          state.containerAliases[op->getResult(0)] =
              ContainerAlias::fromAlloc(op);
          return success();
        }
        if (auto clone = dyn_cast<sim::SimContainerCloneOp>(op)) {
          ContainerAlias alias = ContainerAlias::fromAlloc(op);
          if (clone.getCurrent())
            alias.join(lookupContainerAlias(clone.getCurrent(), state));
          if (clone.getOwned())
            alias.join(lookupContainerAlias(clone.getInput(), state));
          state.containerAliases[clone.getResult()] = std::move(alias);
          return success();
        }
        if (isa<sim::SimStringLiteralOp, sim::SimManagedWatchOp,
                sim::SimManagedWatchNullOp, sim::SimObserverBindOp>(op))
          return success();
        if (isa<sim::SimContainerWriteOp, sim::SimAssocWriteOp,
                sim::SimAssocSetDefaultOp, sim::SimContainerDeleteOp,
                sim::SimContainerSwapOp, sim::SimContainerImportFixedOp,
                sim::SimQueueDeleteOp, sim::SimQueuePopOp,
                sim::SimQueueInsertOp, sim::SimQueuePushBackOp,
                sim::SimAssocDeleteOp>(op)) {
          auto resolved = resolveContainerRanges(op->getOperand(0), state);
          if (!resolved)
            return failure();
          for (Range target : *resolved) {
            ElementKey key =
                isa<sim::SimContainerWriteOp, sim::SimAssocWriteOp>(op)
                    ? extractContainerWriteKey(op, target, state)
                    : ElementKey::whole(target);
            containerWriteRoots.insert(target.root);
            auto &opKeys = elementWrites[op];
            if (!llvm::is_contained(opKeys, key))
              opKeys.push_back(key);
            Ranges access{target};
            unite(writes[op], access);
            if (state.elementWritten.overlaps(key)) {
              state.elementRepeated.insert(key);
              state.repeated.unite(access);
            }
            state.elementWritten.insert(key);
            state.written.unite(access);
            state.assigned.unite(access);
          }
          // Storing a container handle inside another container may transfer
          // ownership to that outer container; mark its allocation published
          // conservatively when the outer container aliases design storage or
          // takes ownership.
          for (unsigned i = 1; i < op->getNumOperands(); ++i)
            if (isContainerType(op->getOperand(i).getType()) &&
                (!resolved->empty() || op->hasAttr("owned")))
              publishContainer(op->getOperand(i), std::nullopt, state);
          for (Value res : op->getResults())
            if (isContainerType(res.getType()))
              state.containerAliases[res] = ContainerAlias::makeUnknown();
          return success();
        }
        if (isa<sim::SimTimeNowOp, sim::SimAssertionEnabledOp, sim::SimErrorOp,
                sim::SimCoveragePointHitOp>(op))
          return success();
        // A deferred assertion report is queued with captured values; it
        // matures in the Observed region and is reported in the Reactive
        // region, both after Active (IEEE 1800-2023 16.4.1). Its flush epoch
        // is ordinary storage above.
        if (isa<sim::SimDeferredEnqueueOp>(op))
          return success();
        if (auto spawn = dyn_cast<sim::SimSpawnOp>(op);
            spawn && sim::isDeferredReportSpawn(spawn))
          return success();
        if (auto display = dyn_cast<sim::SimDisplayOp>(op)) {
          constexpr uint32_t valueFlags =
              TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_OMITTED |
              TALOS_RT_OUTPUT_ITEM_REAL | TALOS_RT_OUTPUT_ITEM_REAL_TIME;
          if (llvm::all_of(display.getItemFlags(),
                           [&](int32_t flags) {
                             return !(uint32_t(flags) & ~valueFlags);
                           }) &&
              llvm::all_of(display.getItems().getTypes(), [](Type type) {
                return isPlainValueType(type) ||
                       isa<sim::BytesType, FloatType>(type);
              }))
            return success();
        }
      }
      if (values)
        values->pure(op, state.constants);
      if (!isMemoryEffectFree(op))
        return failure();
      if (orderingOnly) {
        if (auto select = dyn_cast<SelectLikeOpInterface>(op);
            select && isContainerType(op->getResult(0).getType())) {
          ContainerAlias alias =
              lookupContainerAlias(select.getTrueValue(), state);
          alias.join(lookupContainerAlias(select.getFalseValue(), state));
          state.containerAliases[op->getResult(0)] = std::move(alias);
        } else if (isa<sim::SimManagedNullOp>(op) &&
                   isContainerType(op->getResult(0).getType())) {
          state.containerAliases[op->getResult(0)] = ContainerAlias{};
        } else {
          for (Value res : op->getResults())
            if (isContainerType(res.getType()))
              state.containerAliases[res] = ContainerAlias::makeUnknown();
        }
      }
      return success();
    }
    Value value = store ? ActivationMemoryAnalysis::getWriteHandle(store)
                        : load->getOperand(0);
    auto fact = reference(value, state);
    if (fact && fact->resource == schedule::ComputeResourceKind::Local) {
      if (load) {
        privateReads.insert(load);
        if (orderingOnly && isContainerType(load->getResult(0).getType()))
          state.containerAliases[load->getResult(0)] =
              ContainerAlias::makeUnknown();
      } else if (orderingOnly) {
        if (auto refStore = dyn_cast<sim::SimRefStoreOp>(op);
            refStore && isContainerType(refStore.getValue().getType()))
          publishContainer(refStore.getValue(), std::nullopt, state);
      }
      if (!values)
        return success();
      auto slot = localRoots.find(getLocalSlot(value));
      const ReachingDefinitions *cell = slot == localRoots.end()
                                            ? nullptr
                                            : state.reaching.find(slot->second);
      if (!cell || !fact->width || fact->low > cell->width ||
          fact->width > cell->width - fact->low) {
        untrackedLocalSlots = true;
        if (load)
          values->pure(op, state.constants);
        return success();
      }
      auto span = sim::getProvenanceSpan(value.getType());
      bool exact = !fact->dynamic && span && fact->width == *span;
      if (load)
        readReaching(*cell, load, value, *fact, exact);
      else
        writeReaching(*state.reaching.write(slot->second), store, *fact, exact,
                      /*publication=*/{});
      return success();
    }
    // A drive is a write only where this driver is the sole strong
    // contribution (IEEE 1800-2023 6.6.1); any other resolution stays an
    // unsupported effect. A dynamic selector may leave the driver's own
    // partition on a sparse net, so it keeps the single-driver requirement.
    if (isa<sim::SimDriverDriveOp>(op) &&
        (!fact || !fact->descriptor ||
         fact->resource != schedule::ComputeResourceKind::Net ||
         !(provenance.hasIsolatedSingleDriver(*fact->descriptor) ||
           (!fact->dynamic && provenance.hasExclusiveDriverSlice(
                                  *fact->descriptor, fact->low, fact->width)))))
      return failure();
    auto root = fact && fact->descriptor
                    ? ActivationMemoryAnalysis::getRoot(fact->resource,
                                                        *fact->descriptor)
                    : std::nullopt;
    if (!root || !fact->width || fact->low > fact->rootWidth ||
        fact->width > fact->rootWidth - fact->low) {
      // A merged handle may select storage, a resolved net or a private slot.
      // Loads follow all possible reaching versions and the selector.
      // A merged store is never a definite write. Inputs mode can weakly
      // update each private candidate and expose every canonical publication;
      // a final per-lane publication proof still requires an exact target.
      auto possible = candidates(value, state);
      if (possible.empty())
        return failure();
      ambiguousReferences |= bool(store) && !inputsOnly;
      Ranges access;
      bool hasPrivateCandidate = false;
      for (const auto &candidate : possible) {
        bool local = candidate.resource == schedule::ComputeResourceKind::Local;
        uint64_t root = local ? *candidate.descriptor
                              : *ActivationMemoryAnalysis::getRoot(
                                    candidate.resource, *candidate.descriptor);
        if (local) {
          hasPrivateCandidate = true;
          if (load)
            privateReads.insert(load);
        } else
          access.push_back({root, candidate.low, candidate.width});
        if (!values)
          continue;
        if (store) {
          if (!inputsOnly)
            continue;
          if (!local) {
            values->publication(store, {root, candidate.low, candidate.width},
                                /*exact=*/false);
            continue;
          }
          ReachingDefinitions *cell = state.reaching.write(root);
          if (!cell)
            return failure();
          writeReaching(*cell, store, candidate, /*exact=*/false, {});
          continue;
        }
        auto span = sim::getProvenanceSpan(value.getType());
        bool exact = !candidate.dynamic && span && candidate.width == *span;
        if (inputsOnly && !local) {
          auto cell = incomingCell(root, candidate, state);
          readReaching(cell, load, value, candidate, exact);
          continue;
        }
        if (local && !state.reaching.find(root))
          return failure();
        readReaching(trackedCell(state, root, candidate.rootWidth), load, value,
                     candidate, exact);
      }
      normalize(access);
      mixedPrivateWrites |=
          bool(store) && hasPrivateCandidate && !access.empty();
      if (load) {
        if (!access.empty())
          unite(reads[op], access);
        state.exposed.unite(state.assigned.subtractFrom(access));
        if (orderingOnly && isContainerType(load->getResult(0).getType())) {
          if (hasPrivateCandidate || access.empty()) {
            state.containerAliases[load->getResult(0)] =
                ContainerAlias::makeUnknown();
          } else {
            ContainerAlias alias;
            alias.targets.unite(access);
            state.containerAliases[load->getResult(0)] = std::move(alias);
          }
        }
      } else {
        // An empty canonical range is a private-only access, not a design
        // publication. Slicing uses inventory membership to retain its local
        // definitions; an empty entry would let it erase a selected store.
        if (!access.empty())
          unite(writes[op], access);
        if (orderingOnly) {
          if (auto refStore = dyn_cast<sim::SimRefStoreOp>(op);
              refStore && isContainerType(refStore.getValue().getType())) {
            publishContainer(
                refStore.getValue(),
                hasPrivateCandidate ? std::optional<Ranges>{} : access, state);
            for (Range r : access) {
              containerWriteRoots.insert(r.root);
              ElementKey whole = ElementKey::whole(r);
              auto &opKeys = elementWrites[op];
              if (!llvm::is_contained(opKeys, whole))
                opKeys.push_back(whole);
              if (state.elementWritten.overlaps(whole)) {
                state.elementRepeated.insert(whole);
                state.repeated.unite({r});
              }
              state.elementWritten.insert(whole);
            }
          }
        }
        state.repeated.unite(state.written.intersectWith(access));
        state.written.unite(access);
      }
      return success();
    }
    auto span = sim::getProvenanceSpan(value.getType());
    bool exact = !fact->dynamic && span && fact->width == *span;
    Type accessedType =
        store ? ActivationMemoryAnalysis::getStoredValue(store).getType()
              : load->getResult(0).getType();
    Ranges access =
        logical.access(accessedType, {*root, fact->low, fact->width}, exact);
    // Port-connected nets merge into one simulated net (IEEE 1800-2023
    // 23.3.3.7), so a drive of an exclusive slice (6.6.1, Table 6-2) updates
    // every collapsed member. Record the write on each alias as the compute
    // graph expands producers, so ordering, self-feedback through a port and
    // exclusive-writer proofs see the same roots; a later read of an alias in
    // this activation sees this value.
    SmallVector<HandleDataflowAnalysis::DriveAlias> aliases;
    if (store && isa<sim::SimDriverDriveOp>(op) && !fact->dynamic)
      aliases = provenance.getExclusiveDriveAliases(*fact->descriptor,
                                                    fact->low, fact->width);
    for (const auto &alias : aliases) {
      auto aliasRoot = ActivationMemoryAnalysis::getRoot(
          schedule::ComputeResourceKind::Net, alias.net);
      if (!aliasRoot || alias.low > alias.rootWidth ||
          alias.width > alias.rootWidth - alias.low)
        return failure();
      access.push_back({*aliasRoot, alias.low, alias.width});
    }
    if (!aliases.empty())
      normalize(access);
    if (values) {
      ReachingDefinitions incoming;
      if (inputsOnly)
        incoming = incomingCell(*root, *fact, state);
      else
        trackedCell(state, *root, fact->rootWidth);
      if (load)
        readReaching(inputsOnly ? incoming : *state.reaching.find(*root), load,
                     value, *fact, exact);
      else
        writeReaching(inputsOnly ? incoming : *state.reaching.write(*root),
                      store, *fact, exact,
                      Range{*root, fact->low, fact->width});
      for (const auto &alias : aliases) {
        uint64_t aliasRoot = *ActivationMemoryAnalysis::getRoot(
            schedule::ComputeResourceKind::Net, alias.net);
        HandleFact aliasFact = *fact;
        aliasFact.descriptor = alias.net;
        aliasFact.low = alias.low;
        aliasFact.width = alias.width;
        aliasFact.rootWidth = alias.rootWidth;
        // An ascending run receives the driven lanes from `drivenLow` one
        // to one; a reversed run receives them bit by bit in reverse order.
        ReachingDefinitions incoming;
        ReachingDefinitions *cell;
        if (inputsOnly) {
          incoming = incomingCell(aliasRoot, aliasFact, state);
          cell = &incoming;
        } else {
          trackedCell(state, aliasRoot, alias.rootWidth);
          cell = state.reaching.write(aliasRoot);
        }
        if (!exact || !alias.reversed) {
          writeReaching(*cell, store, aliasFact, exact,
                        Range{aliasRoot, alias.low, alias.width},
                        alias.drivenLow);
          continue;
        }
        for (uint64_t bit = 0; bit != alias.width; ++bit) {
          HandleFact bitFact = aliasFact;
          bitFact.low = alias.low + bit;
          bitFact.width = 1;
          writeReaching(*cell, store, bitFact, /*exact=*/true,
                        Range{aliasRoot, bitFact.low, 1},
                        alias.drivenLow + alias.width - 1 - bit);
        }
      }
    }
    if (load) {
      unite(reads[op], access);
      state.exposed.unite(state.assigned.subtractFrom(access));
      if (orderingOnly && isContainerType(load->getResult(0).getType())) {
        ContainerAlias alias;
        alias.targets.unite(access);
        state.containerAliases[load->getResult(0)] = std::move(alias);
      }
    } else {
      // Storing a lazily allocated container back to its variable right after
      // the element write that allocated it is the same statement, not a
      // second publication of the variable. Canonicalization may replace the
      // commit block's argument with the predecessor's container handle.
      bool isContainerStore = false;
      bool lazyContainerCommit = false;
      SmallVector<Operation *, 2> assocLazyWrites;
      if (orderingOnly) {
        if (auto refStore = dyn_cast<sim::SimRefStoreOp>(op);
            refStore && isContainerType(refStore.getValue().getType())) {
          isContainerStore = true;
          if (Block *pred = op->getBlock()->getSinglePredecessor()) {
            if (auto cond = dyn_cast<cf::CondBranchOp>(pred->getTerminator());
                cond && cond.getTrueDest() == op->getBlock()) {
              if (auto isNull = cond.getCondition()
                                    .getDefiningOp<sim::SimManagedIsNullOp>()) {
                auto nullSource =
                    resolveContainerLoadRange(isNull.getInput(), state);
                bool sameTarget =
                    nullSource && llvm::is_contained(access, *nullSource);
                if (sameTarget) {
                  Value committed = refStore.getValue();
                  if (auto arg = dyn_cast<BlockArgument>(committed);
                      arg && arg.getOwner() == op->getBlock())
                    committed = cond.getTrueDestOperands()[arg.getArgNumber()];
                  bool writtenInPred =
                      llvm::any_of(committed.getUsers(), [&](Operation *user) {
                        return user->getBlock() == pred &&
                               isa<sim::SimContainerWriteOp,
                                   sim::SimAssocWriteOp>(user) &&
                               user->getOperand(0) == committed;
                      });
                  bool assocLazyInBlock = false;
                  if (!writtenInPred &&
                      isa_and_nonnull<sim::SimAssocCreateOp>(
                          committed.getDefiningOp()) &&
                      committed.getDefiningOp()->getBlock() == op->getBlock()) {
                    for (Operation *user : committed.getUsers())
                      if (user->getBlock() == op->getBlock() &&
                          isa<sim::SimAssocWriteOp>(user) &&
                          user->getOperand(0) == committed)
                        assocLazyWrites.push_back(user);
                    assocLazyInBlock = !assocLazyWrites.empty();
                  }
                  lazyContainerCommit = writtenInPred || assocLazyInBlock;
                }
              }
            }
          }
          // Record that this container handle (and any allocation sites it may
          // originate from) is now published at `access`, so later mutations
          // through the same handle are recorded as design writes.
          publishContainer(refStore.getValue(), access, state);
        }
      }
      unite(writes[op], access);
      if (isContainerStore) {
        if (!lazyContainerCommit) {
          for (Range r : access) {
            containerWriteRoots.insert(r.root);
            ElementKey whole = ElementKey::whole(r);
            auto &opKeys = elementWrites[op];
            if (!llvm::is_contained(opKeys, whole))
              opKeys.push_back(whole);
            if (state.elementWritten.overlaps(whole)) {
              state.elementRepeated.insert(whole);
              state.repeated.unite({r});
            }
            state.elementWritten.insert(whole);
          }
        } else if (!assocLazyWrites.empty()) {
          for (Range r : access) {
            containerWriteRoots.insert(r.root);
            for (Operation *writeOp : assocLazyWrites) {
              ElementKey key = extractContainerWriteKey(writeOp, r, state);
              auto &opKeys = elementWrites[op];
              if (!llvm::is_contained(opKeys, key))
                opKeys.push_back(key);
              if (state.elementWritten.overlaps(key)) {
                state.elementRepeated.insert(key);
                state.repeated.unite({r});
              }
              state.elementWritten.insert(key);
            }
          }
        }
      } else {
        state.repeated.unite(state.written.intersectWith(access));
      }
      state.written.unite(access);
      auto span = sim::getProvenanceSpan(value.getType());
      if (!fact->dynamic && span && fact->width == *span)
        state.assigned.unite(access);
    }
    return success();
  }
  ContainerAlias lookupContainerAlias(Value container,
                                      const Memory &state) const {
    auto found = state.containerAliases.find(container);
    if (found != state.containerAliases.end())
      return found->second;
    if (auto loadRange = resolveContainerLoadRange(container, state)) {
      ContainerAlias alias;
      alias.targets.unite({*loadRange});
      return alias;
    }
    return ContainerAlias::makeUnknown();
  }
  /// Resolves a direct `simulation.ref.load` of a container variable even when
  /// the loaded SSA value is no longer live across intermediate blocks.
  std::optional<Range> resolveContainerLoadRange(Value container,
                                                 const Memory &state) const {
    auto loadOp = container.getDefiningOp<sim::SimRefLoadOp>();
    if (!loadOp)
      return std::nullopt;
    auto loadedFact = reference(loadOp.getReference(), state);
    auto span = sim::getProvenanceSpan(loadOp.getReference().getType());
    auto loadedRoot = loadedFact && loadedFact->descriptor
                          ? ActivationMemoryAnalysis::getRoot(
                                loadedFact->resource, *loadedFact->descriptor)
                          : std::nullopt;
    if (!loadedRoot || loadedFact->dynamic || !span ||
        loadedFact->width != *span || loadedFact->low > loadedFact->rootWidth ||
        loadedFact->width > loadedFact->rootWidth - loadedFact->low)
      return std::nullopt;
    return Range{*loadedRoot, loadedFact->low, loadedFact->width};
  }
  /// Records that `container` (and every allocation site it may originate from)
  /// has been published to `targets` (or to an unknown target when nullopt).
  void publishContainer(Value container, std::optional<Ranges> targets,
                        Memory &state) const {
    ContainerAlias pub;
    if (targets)
      pub.targets.unite(*targets);
    else
      pub.unknown = true;
    auto it = state.containerAliases.find(container);
    if (it != state.containerAliases.end()) {
      for (Operation *alloc : it->second.allocs)
        state.publishedAllocs[alloc].join(pub);
      it->second.join(pub);
    } else if (Operation *def = container.getDefiningOp(); isa_and_nonnull<
                   sim::SimContainerCreateOp, sim::SimContainerCreateLikeOp,
                   sim::SimAssocCreateOp, sim::SimContainerCloneOp>(def)) {
      state.publishedAllocs[def].join(pub);
    }
  }
  /// Resolves a container handle SSA value to all canonical design storage
  /// ranges it may alias according to the forward dataflow state. Returns an
  /// empty list when proven private; returns nullopt when the handle may alias
  /// an unresolvable or non-canonical container.
  std::optional<Ranges> resolveContainerRanges(Value container,
                                               const Memory &state) const {
    ContainerAlias alias = lookupContainerAlias(container, state);
    if (alias.unknown)
      return std::nullopt;
    RangeSet combined = alias.targets;
    for (Operation *alloc : alias.allocs) {
      auto pub = state.publishedAllocs.find(alloc);
      if (pub != state.publishedAllocs.end()) {
        if (pub->second.unknown)
          return std::nullopt;
        combined.uniteWith(pub->second.targets);
      }
    }
    return combined.toRanges();
  }
  /// Extracts constant integer/string key (or Whole) from a container or
  /// associative-array access operand.
  ElementKey extractAccessKey(Range target, Type containerType,
                              Value indexOrKey, const Memory &state) const {
    ElementKey key;
    key.container = target;
    key.kind = ElementKey::Kind::Whole;
    if (auto assoc = dyn_cast<sim::AssocArrayType>(containerType)) {
      Type keyType = assoc.getKeyType();
      if (isa<sim::StringType>(keyType)) {
        if (auto lit = indexOrKey.getDefiningOp<sim::SimStringLiteralOp>()) {
          key.kind = ElementKey::Kind::StringKey;
          key.stringKey = lit.getValue().str();
        }
      } else if (auto kw = sim::getPackedWidth(keyType); kw && *kw <= 64) {
        if (auto idx = knownIndex(indexOrKey, state.constants);
            idx && idx.getValue().getBitWidth() <= 64) {
          key.kind = ElementKey::Kind::IntKey;
          key.intKey = idx.getValue().getZExtValue();
        }
      }
    } else {
      if (auto idx = knownIndex(indexOrKey, state.constants);
          idx && !idx.getValue().isNegative() &&
          idx.getValue().getActiveBits() <= 64) {
        key.kind = ElementKey::Kind::IntKey;
        key.intKey = idx.getValue().getZExtValue();
      }
    }
    return key;
  }
  /// Extracts a precise ElementKey for a container/assoc write, narrowing to
  /// a constant bit range or non-union aggregate field when the stored value
  /// is a read-modify-write chain rooted at the same `(target, key)`.
  ElementKey extractContainerWriteKey(Operation *op, Range target,
                                      const Memory &state) const {
    Value container = op->getOperand(0);
    Value indexOrKey = op->getOperand(1);
    Value stored = op->getOperand(2);
    ElementKey key =
        extractAccessKey(target, container.getType(), indexOrKey, state);
    if (key.kind == ElementKey::Kind::Whole)
      return key;
    bool hasSlice = false;
    uint64_t sliceLow = 0, sliceHigh = 0;
    auto mergeSlice = [&](uint64_t low, uint64_t width) {
      if (!width)
        return false;
      if (!hasSlice) {
        sliceLow = low;
        sliceHigh = low + width;
        hasSlice = true;
      } else {
        sliceLow = std::min(sliceLow, low);
        sliceHigh = std::max(sliceHigh, low + width);
      }
      return true;
    };
    Value cur = stored;
    for (unsigned steps = 0; steps < 32; ++steps) {
      Operation *def = cur.getDefiningOp();
      if (!def)
        break;
      if (isa<sim::SimPackedUnflattenOp, sim::SimPackedFlattenOp>(def)) {
        cur = def->getOperand(0);
        continue;
      }
      if (auto insert = dyn_cast<sim::SimLogicInsertOp>(def)) {
        auto width = sim::getPackedWidth(insert.getReplacement().getType());
        if (!width || !mergeSlice(insert.getLowBit(), *width))
          break;
        cur = insert.getInput();
        continue;
      }
      if (auto insert = dyn_cast<sim::SimBitsDynInsertOp>(def)) {
        auto low = knownIndex(insert.getLowBit(), state.constants);
        auto width = sim::getPackedWidth(insert.getReplacement().getType());
        if (!low || low.getValue().isNegative() ||
            low.getValue().getActiveBits() > 64 || !width ||
            !mergeSlice(low.getValue().getZExtValue(), *width))
          break;
        cur = insert.getInput();
        continue;
      }
      if (auto insert = dyn_cast<sim::SimLogicDynInsertOp>(def)) {
        auto low = knownIndex(insert.getLowBit(), state.constants);
        auto width = sim::getPackedWidth(insert.getReplacement().getType());
        if (!low || low.getValue().isNegative() ||
            low.getValue().getActiveBits() > 64 || !width ||
            !mergeSlice(low.getValue().getZExtValue(), *width))
          break;
        cur = insert.getInput();
        continue;
      }
      if (auto insert = dyn_cast<sim::SimAggregateInsertOp>(def)) {
        Type aggType = insert.getInput().getType();
        if (isa<sim::UnpackedUnionType, sim::PackedUnionType>(aggType))
          break;
        int64_t idx = insert.getIndex();
        if (idx < 0 || uint64_t(idx) > UINT_MAX)
          break;
        auto sub = sim::getAggregateProvenanceSubelement(aggType, idx);
        if (!sub || !mergeSlice(sub->first, sub->second))
          break;
        cur = insert.getInput();
        continue;
      }
      if (hasSlice && isa<sim::SimContainerReadOp, sim::SimAssocReadOp>(def)) {
        auto readResolved = resolveContainerRanges(def->getOperand(0), state);
        if (readResolved && readResolved->size() == 1 &&
            readResolved->front() == target) {
          ElementKey readKey = extractAccessKey(
              target, def->getOperand(0).getType(), def->getOperand(1), state);
          if (readKey.kind == key.kind && readKey.intKey == key.intKey &&
              readKey.stringKey == key.stringKey) {
            key.wholeElement = false;
            key.low = sliceLow;
            key.width = sliceHigh - sliceLow;
          }
        }
      }
      break;
    }
    return key;
  }
  /// The tracked cell of `root`, created as its incoming value if absent.
  const ReachingDefinitions &trackedCell(Memory &state, uint64_t root,
                                         uint64_t width) {
    if (const ReachingDefinitions *cell = state.reaching.find(root))
      return *cell;
    ReachingDefinitions cell{width, values->incomingNode(root, width), {}};
    cell.links.push_back(cell.identity());
    return state.reaching.set(root, std::move(cell));
  }
  /// Reaching-value lanes of one root cell for a load.
  void readReaching(const ReachingDefinitions &cell, Operation *load,
                    Value value, const HandleFact &fact, bool exact) {
    auto links = projectLinks(cell.links, fact.low, fact.width);
    if (!exact)
      for (auto &link : links) {
        link.low = 0;
        link.width = valueSpan(load->getResult(0));
        link.mapping = LaneMapping::AllToAll;
      }
    links.push_back(values->valueLink(value, valueSpan(load->getResult(0))));
    values->append(values->valueNode(load->getResult(0)), links);
  }
  /// The new reaching definition of a store. A design store also records its
  /// publication; a private slot store does not. An exact write places the
  /// stored value's lanes from `lane` onto the written bits.
  void writeReaching(ReachingDefinitions &cell, Operation *store,
                     const HandleFact &fact, bool exact,
                     std::optional<Range> publication, uint64_t lane = 0) {
    unsigned node = publication
                        ? values->publication(store, *publication, exact, lane)
                        : values->privateStore(cast<sim::SimRefStoreOp>(store));
    if (exact) {
      auto retained = projectLinks(cell.links, 0, fact.low);
      llvm::append_range(retained,
                         projectLinks(cell.links, fact.low + fact.width,
                                      cell.width - fact.low - fact.width,
                                      fact.low + fact.width));
      cell.links = std::move(retained);
    }
    uint64_t span = valueSpan(ActivationMemoryAnalysis::getStoredValue(store));
    cell.links.push_back(
        {fact.low, fact.width, node, exact ? lane : 0,
         exact ? span - std::min(lane, span) : span,
         exact ? LaneMapping::Identity : LaneMapping::AllToAll});
    normalize(cell.links);
  }
  sim::SimFuncOp function;
  ValueLiveness &liveness;
  LogicalLanes logical;
  const HandleDataflowResult &handleResult;
  const HandleFacts &handles;
  const HandleDataflowAnalysis &provenance;
  unsigned maximumPartitions;
  ActivationValueGraph *values;
  Operation *symbols;
  bool inputsOnly;
  bool orderingOnly;
  SymbolTableCollection symbolTables;
  DenseMap<Operation *, ReadOnlyCallSummary> callSummaries;
  SmallVector<BoundedLoop, 0> loops;
  DenseMap<Block *, SmallVector<unsigned, 2>> blockLoops;
  BlockWorklist worklist;
  DenseMap<Operation *, SmallVector<unsigned, 1>> loopConditions;
  DenseMap<Block *, SmallVector<Value>> liveControlValues;
};
} // namespace

ActivationMemoryAnalysis::ActivationMemoryAnalysis(
    sim::SimFuncOp function, const HandleDataflowAnalysis &handleAnalysis,
    unsigned maximumPartitions, DependencyMode mode, Operation *symbols) {
  if (function.isExternal() || function.getBody().empty())
    return;
  if (!symbols)
    symbols = function->getParentOp();
  auto handleResult = handleAnalysis.analyze(function);
  const auto &handles = handleResult.facts;
  LogicalLanes layout;
  DenseMap<uint64_t, ArrayRef<Range>> rootLanes;
  DenseSet<uint64_t> conflictingLayouts;
  // Dynamic element selectors retain the enclosing root as their may-range.
  // Recover its logical lanes from exact whole-root views. Disagreeing views
  // keep the conservative span, independent of handle-map iteration order.
  for (auto [value, fact] : handles) {
    auto root = fact.descriptor ? getRoot(fact.resource, *fact.descriptor)
                                : std::nullopt;
    if (!root || fact.dynamic || fact.low || fact.width != fact.rootWidth ||
        sim::getProvenanceSpan(value.getType()) != fact.rootWidth ||
        conflictingLayouts.contains(*root))
      continue;
    Type type = value.getType();
    if (auto reference = dyn_cast<sim::RefType>(type))
      type = reference.getElementType();
    else if (auto net = dyn_cast<sim::NetType>(type))
      type = net.getElementType();
    else if (auto driver = dyn_cast<sim::DriverType>(type))
      type = driver.getElementType();
    else
      continue;
    auto lanes = layout.get(type);
    auto [found, inserted] = rootLanes.try_emplace(*root, lanes);
    if (!inserted && found->second != lanes) {
      rootLanes.erase(found);
      conflictingLayouts.insert(*root);
    }
  }
  auto filterPadding = [&](Ranges &ranges) {
    Ranges filtered;
    for (auto range : ranges) {
      auto lanes = rootLanes.lookup(range.root);
      if (lanes.empty()) {
        filtered.push_back(range);
        continue;
      }
      for (auto lane : lanes) {
        uint64_t low = std::max(range.low, lane.low);
        uint64_t end = std::min(range.low + range.width, lane.low + lane.width);
        if (low < end)
          filtered.push_back({range.root, low, end - low});
      }
    }
    ranges = std::move(filtered);
    normalize(ranges);
  };
  // The value graph enumerates every value live into a block. The dense
  // memory transfer only asks whether particular values are live, so it
  // computes liveness per value on demand.
  std::optional<Liveness> blockLiveness;
  std::unique_ptr<ActivationValueGraph> values;
  if (mode == DependencyMode::Inputs ||
      mode == DependencyMode::ReachingValues) {
    blockLiveness.emplace(function);
    values = std::make_unique<ActivationValueGraph>(function, rootLanes,
                                                    *blockLiveness);
    if (failed(values->initialize())) {
      dependencyFailure = "control flow";
      values.reset();
    }
  }
  ValueLiveness valueLiveness;
  auto solver = std::make_unique<DataFlowSolver>();
  auto *analysis = solver->load<ActivationDataflow>(
      function, handleResult, handleAnalysis, maximumPartitions, values.get(),
      symbols, mode, valueLiveness);
  if (failed(solver->initializeAndRun(function)) || !analysis->exit) {
    unsupported = analysis->unsupported;
    return;
  }
  valid = true;
  partitions = analysis->partitions;
  blockVisits = analysis->blockVisits;
  liveIns = analysis->exit->exposed.toRanges();
  mayWrites = analysis->exit->written.toRanges();
  mustWrites = analysis->exit->assigned.toRanges();
  repeatedWrites = analysis->exit->repeated.toRanges();
  elementMayWrites = std::move(analysis->exit->elementWritten.entries);
  elementRepeatedWrites = std::move(analysis->exit->elementRepeated.entries);
  elementWrites = std::move(analysis->elementWrites);
  containerWriteRoots = std::move(analysis->containerWriteRoots);
  reads = std::move(analysis->reads);
  privateReads = std::move(analysis->privateReads);
  mixedPrivateWrites = analysis->mixedPrivateWrites;
  writes = std::move(analysis->writes);
  filterPadding(liveIns);
  filterPadding(mayWrites);
  filterPadding(mustWrites);
  filterPadding(repeatedWrites);
  for (auto &[op, ranges] : reads)
    filterPadding(ranges);
  for (auto &[op, ranges] : writes)
    filterPadding(ranges);
  auto finalMemory = std::move(analysis->exit->reaching);
  bool untrackedLocalSlots = analysis->untrackedLocalSlots;
  bool ambiguousReferences = analysis->ambiguousReferences;
  // The sparse graph owns its definition links. Release the dense CFG states
  // before solving it, rather than retaining both complete lattices at once.
  solver.reset();
  if (values) {
    if (untrackedLocalSlots)
      dependencyFailure = "private slot";
    else if (ambiguousReferences)
      dependencyFailure = "reference store";
    else if (failed(values->solve(valueInputs, finalInputs, finalStateInputs,
                                  finalMemory, mayWrites, publications,
                                  mode == DependencyMode::Inputs)))
      dependencyFailure = "lane dataflow";
    else {
      inputDependencies = true;
      valueDependencies = mode == DependencyMode::ReachingValues;
      dependencyFailure = {};
    }
    valueNodes = values->size();
    valueVisits = values->getVisitCount();
  }
}
bool ActivationMemoryAnalysis::hasIdempotentFinalState() const {
  return hasValueDependencies() &&
         intersect(finalStateInputs, mayWrites).empty();
}
bool ActivationMemoryAnalysis::hasCompleteWrites() const {
  return valid && subtract(mayWrites, mustWrites).empty();
}
} // namespace talos::analysis
