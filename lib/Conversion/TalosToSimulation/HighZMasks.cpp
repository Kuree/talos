//===- HighZMasks.cpp - The high-impedance bits of two-state drivers ------===//

#include "HighZMasks.h"

#include "CaseChecks.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"

using namespace mlir;

namespace talos::simlowering {

static constexpr uint64_t maxOperations = 1u << 16;

static std::optional<StringRef> getReferencedPath(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedPath();
  return std::nullopt;
}

static Type getSemanticType(Operation *op) {
  auto type = op->getAttrOfType<TypeAttr>("semantic_type");
  return type ? type.getValue() : Type{};
}

static std::optional<unsigned> getWidth(Operation *expr) {
  Type st = getSemanticType(expr);
  if (!st || isa<semantic::VoidType>(st))
    return std::nullopt;
  FailureOr<Type> norm = queryNormalizedSemanticType(expr);
  Type scalar = succeeded(norm) ? sim::getPackedScalarType(*norm) : Type{};
  return scalar ? sim::getPackedWidth(scalar) : std::nullopt;
}

/// Strictly two-state SystemVerilog types (IEEE 1800-2023 6.11) cannot hold z.
static bool isDeclaredTwoState(Type type) {
  if (!type)
    return false;
  if (auto i = dyn_cast<semantic::IntegralType>(type)) {
    using F = semantic::SVIntegralFlavor;
    return llvm::is_contained(
        {F::Bit, F::ShortInt, F::Int, F::LongInt, F::Byte}, i.getFlavor());
  }
  if (auto a = dyn_cast<semantic::RangedPackedArrayType>(type))
    return isDeclaredTwoState(a.getElementType());
  if (auto a = dyn_cast<semantic::RangedUnpackedArrayType>(type))
    return isDeclaredTwoState(a.getElementType());
  if (auto e = dyn_cast<semantic::EnumType>(type))
    return isDeclaredTwoState(e.getBaseType());
  if (auto s = dyn_cast<semantic::SourceAggregateType>(type))
    return !s.getFields().empty() &&
           llvm::all_of(s.getFields(), [](Attribute a) {
             auto d = dyn_cast<DictionaryAttr>(a);
             auto t = d ? d.getAs<TypeAttr>("type") : TypeAttr{};
             return t && isDeclaredTwoState(t.getValue());
           });
  return isa<semantic::RealType, semantic::RealtimeType,
             semantic::ShortRealType, semantic::StringType>(type);
}

static bool hasHighZ(StringRef s) {
  return s.find_first_of("zZ?") != StringRef::npos;
}

static StringRef getPrimitiveName(Operation *unit) {
  auto p = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto n = p ? p->getAttrOfType<StringAttr>("primitive_name") : StringAttr{};
  return n ? n.getValue() : StringRef{};
}

static bool isTristateOrMos(Operation *unit) {
  return llvm::is_contained({"bufif0", "bufif1", "notif0", "notif1", "nmos",
                             "pmos", "cmos", "rnmos", "rpmos", "rcmos"},
                            getPrimitiveName(unit));
}

static bool isShiftOp(semantic::SVBinaryOperator op) {
  using B = semantic::SVBinaryOperator;
  return llvm::is_contained({B::LogicalShiftLeft, B::LogicalShiftRight,
                             B::ArithmeticShiftLeft, B::ArithmeticShiftRight},
                            op);
}

static bool isSelfHeld(sim::NetResolutionKind kind) {
  using K = sim::NetResolutionKind;
  return llvm::is_contained({K::Tri0, K::Tri1, K::Supply0, K::Supply1}, kind);
}

static std::optional<StringRef> getLiteralZ(Operation *op) {
  for (StringRef attr : {StringRef("two_state_pattern"),
                         StringRef(elaboratedConstantAttrName),
                         StringRef("constant_value"),
                         StringRef("unbased_literal_spelling")})
    if (auto s = op->getAttrOfType<StringAttr>(attr);
        s && hasHighZ(s.getValue()))
      return s.getValue();
  return std::nullopt;
}

static void collectTargets(Operation *target,
                           SmallVectorImpl<StringRef> &paths) {
  if (!target)
    return;
  if (auto p = getReferencedPath(target)) {
    paths.push_back(*p);
    return;
  }
  SmallVector<Operation *> ch = getChildren(target);
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(target)) {
    if (!ch.empty())
      collectTargets(ch.front(), paths);
  } else if (isa<semantic::SVConcatenationExpressionOp,
                 semantic::SVSimpleAssignmentPatternExpressionOp>(target)) {
    for (Operation *c : ch)
      collectTargets(c, paths);
  } else if (auto st = dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
                 target)) {
    size_t i = 0;
    for (int64_t r : st.getStreamWithFlags()) {
      i += r ? 1 : 0;
      if (i < ch.size())
        collectTargets(ch[i], paths);
      ++i;
    }
  }
}

static bool isConstantOp(Operation *op,
                         const llvm::StringMap<Operation *> &symbols) {
  if (!op)
    return false;
  if (getElaboratedConstantSpelling(op) ||
      isa<semantic::SVIntegerLiteralOp,
          semantic::SVUnbasedUnsizedIntegerLiteralOp>(op))
    return true;
  if (auto ref = op->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
    return isa_and_nonnull<semantic::SVParameterSymbolOp>(
        symbols.lookup(ref.getLeafReference().getValue()));
  return false;
}

HighZMasks::HighZMasks(semantic::SVRootSymbolOp semanticRoot,
                       const llvm::StringMap<Operation *> &symbols,
                       const llvm::StringMap<DescriptorInfo> &descriptors,
                       const PreparedPortAliases &ports)
    : semanticRoot(semanticRoot), symbols(symbols), descriptors(descriptors),
      ports(ports),
      purity(
          [&symbols](SymbolRefAttr ref) {
            return symbols.lookup(ref.getLeafReference().getValue());
          },
          readsRetainedStorage, caseCannotReport),
      builder(semanticRoot.getContext()) {
  twoStates =
      native::has<native::TwoState>(semanticRoot->getParentOfType<ModuleOp>());
  if (twoStates)
    builder.setInsertionPointToEnd(&scratch.emplaceBlock());
}

//===----------------------------------------------------------------------===//
// Building blocks
//===----------------------------------------------------------------------===//

Operation *HighZMasks::copy(Operation *op) {
  op->walk([&](Operation *) { ++created; });
  return builder.clone(*op);
}

template <typename OpTy>
OpTy HighZMasks::create(Operation *source, Type type,
                        ArrayRef<NamedAttribute> attrsIn,
                        ArrayRef<Operation *> children) {
  ++created;
  NamedAttrList attrs(attrsIn);
  for (StringRef k : {"node_id", "source_file", "source_line", "source_column",
                      "source_range"})
    if (Attribute v = source->getAttr(k))
      attrs.set(k, v);
  attrs.set("semantic_type", TypeAttr::get(type));
  auto op = OpTy::create(builder, source->getLoc(), TypeRange{}, ValueRange{},
                         attrs.getAttrs());
  Block &body = op->getRegion(0).emplaceBlock();
  for (Operation *c : children)
    c->moveBefore(&body, body.end());
  return op;
}

Operation *HighZMasks::rebuild(Operation *shape,
                               ArrayRef<Operation *> children) {
  ++created;
  Operation *op = shape->cloneWithoutRegions();
  builder.insert(op);
  for (StringRef k : {StringRef("two_state_pattern"),
                      StringRef(elaboratedConstantAttrName),
                      StringRef(foldedConstantAttrName)})
    op->removeAttr(k);
  Block &body = op->getRegion(0).emplaceBlock();
  for (Operation *c : children)
    c->moveBefore(&body, body.end());
  return op;
}

Operation *HighZMasks::constant(Operation *source, Type type,
                                const APInt &value) {
  llvm::SmallString<64> digits;
  value.toStringUnsigned(digits, 2);
  auto spelling =
      builder.getStringAttr(Twine(value.getBitWidth()) + "'b" + digits.str());
  return create<semantic::SVIntegerLiteralOp>(
      source, type, builder.getNamedAttr("constant_value", spelling), {});
}

Operation *HighZMasks::orZero(Operation *mask, Operation *source) {
  return mask ? mask
              : constant(source, getSemanticType(source),
                         APInt::getZero(getWidth(source).value_or(1)));
}

StringRef HighZMasks::getNetName(StringRef path) const {
  llvm::StringSet<> visited;
  while (true) {
    auto alias = ports.aliases.find(path);
    if (alias == ports.aliases.end() || !visited.insert(path).second)
      return path;
    path = alias->second;
  }
}

std::string HighZMasks::describeSource(Operation *expr) const {
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp,
             semantic::SVConversionExpressionOp>(expr)) {
    SmallVector<Operation *> ch = getChildren(expr);
    if (ch.empty())
      break;
    expr = ch.front();
  }
  if (auto path = getReferencedPath(expr))
    return ("'" + Twine(*path) + "'").str();
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expr);
      call && !call.getIsSystemCall())
    return ("function '" + Twine(call.getCalleeName()) + "'").str();
  return "this expression";
}

//===----------------------------------------------------------------------===//
// Conservative z-reachability
//===----------------------------------------------------------------------===//

void HighZMasks::indexSignals() {
  if (std::exchange(indexed, true))
    return;
  if (topology.design) {
    for (Operation &op : topology.design.getBody().front()) {
      if (auto net = dyn_cast<sim::SimNetDeclOp>(op)) {
        switchGroups.insert(net.getId());
        netKinds[net.getId()] = net.getResolutionKind();
      } else if (auto c = dyn_cast<sim::SimNetConnectDeclOp>(op)) {
        switchGroups.unionSets(c.getLhsNetId(), c.getRhsNetId());
      } else if (auto p = dyn_cast<sim::SimPassSwitchDeclOp>(op)) {
        switchGroups.unionSets(p.getLhsNetId(), p.getRhsNetId());
      }
    }
    if (topology.clockedNets)
      for (uint64_t id : *topology.clockedNets)
        if (netKinds.contains(id))
          clockedGroups.insert(switchGroups.getLeaderValue(id));
  }
  for (const HighZNetDriverSpan &span : topology.driverSpans)
    if (span.width != 0)
      directNetDrivers[span.netId].push_back(&span);

  auto addWrite = [&](StringRef path, Operation *rhs, bool isForce) {
    StringRef name = getNetName(path);
    varWriteExprs[name].push_back(rhs);
    if (!isForce)
      return;
    auto it = descriptors.find(path);
    if (it == descriptors.end())
      it = descriptors.find(name);
    if (it != descriptors.end() &&
        it->second.kind == DescriptorInfo::Kind::Net &&
        netKinds.contains(it->second.id))
      forcedNetGroupExprs[switchGroups.getLeaderValue(it->second.id)].push_back(
          rhs);
  };
  auto addLhsWrites = [&](Operation *lhs, Operation *rhs, bool isForce) {
    if (auto src = lhs->getAttrOfType<StringAttr>(clockingSourcePathAttrName))
      addWrite(src.getValue(), rhs, isForce);
    SmallVector<StringRef, 2> targets;
    collectTargets(lhs, targets);
    for (StringRef t : targets)
      addWrite(t, rhs, isForce);
  };

  semanticRoot->walk([&](Operation *op) {
    if (auto var = dyn_cast<semantic::SVVariableSymbolOp>(op)) {
      if (!var->getParentOfType<semantic::SVSubroutineSymbolOp>())
        if (auto init = getChildren(var); init.size() == 1)
          addWrite(getHierarchyName(var), init.front(), false);
    } else if (auto conn = dyn_cast<semantic::SVPortConnectionOp>(op)) {
      if (conn.getDirection() == semantic::SVArgumentDirection::In) {
        if (Operation *actual = getSingleRegionRoot(conn.getActual())) {
          if (Operation *in = getSingleRegionRoot(conn.getInternal()))
            addLhsWrites(in, actual, false);
          else if (auto p = conn.getInternalPath())
            addWrite(*p, actual, false);
        }
      } else if (conn.getDirection() == semantic::SVArgumentDirection::Out) {
        auto assign = dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(
            getSingleRegionRoot(conn.getActual()));
        SmallVector<Operation *> ch =
            assign ? getChildren(assign) : SmallVector<Operation *>{};
        if (ch.empty())
          return;
        if (Operation *in = getSingleRegionRoot(conn.getInternal())) {
          addLhsWrites(ch.front(), in, false);
        } else if (auto p = conn.getInternalPath()) {
          SmallVector<StringRef, 2> targets;
          collectTargets(ch.front(), targets);
          for (StringRef t : targets)
            varWritePaths[getNetName(t)].push_back(p->str());
        }
      }
    } else if (auto assign = dyn_cast<semantic::SVAssignmentExpressionOp>(op)) {
      Operation *parent = assign->getParentOp();
      if (isa_and_nonnull<semantic::SVPortConnectionOp,
                          semantic::SVPrimitiveInstanceSymbolOp>(parent))
        return;
      SmallVector<Operation *> ch = getChildren(assign);
      size_t lhs = assign.getHasTimingControl() ? 1 : 0;
      if (ch.size() < lhs + 2)
        return;
      auto proc =
          dyn_cast_or_null<semantic::SVProceduralAssignStatementOp>(parent);
      addLhsWrites(ch[lhs], ch[lhs + 1], proc && proc.getIsForce());
    } else if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
               call && call.getHasOutputArguments()) {
      SmallVector<Operation *> args = getChildren(call);
      auto markOpaque = [&] {
        for (Operation *arg : args) {
          SmallVector<StringRef, 2> targets;
          collectTargets(arg, targets);
          for (StringRef t : targets)
            varOpaqueWrite.insert(getNetName(t));
        }
      };
      if (call.getIsSystemCall()) {
        if (llvm::is_contained({"$readmemb", "$readmemh", "$fscanf", "$sscanf",
                                "$fread", "$value$plusargs"},
                               call.getCalleeName()))
          markOpaque();
        return;
      }
      SymbolRefAttr ref = call.getReferencedSymbolAttr();
      auto callee = ref ? dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
                              symbols.lookup(ref.getLeafReference().getValue()))
                        : semantic::SVSubroutineSymbolOp{};
      if (!callee || callee.getIsDpiImport().value_or(false))
        return markOpaque();
      size_t idx = 0;
      for (Operation *c : getChildren(callee))
        if (auto f = dyn_cast<semantic::SVFormalArgumentSymbolOp>(c)) {
          if (idx < args.size() &&
              f.getDirection() != semantic::SVArgumentDirection::In)
            addLhsWrites(args[idx], call, false);
          ++idx;
        }
    }
  });
}

bool HighZMasks::mayProduceZ(Operation *root, Operation *localScope) {
  if (!root)
    return false;
  bool found = false;
  auto hit = [&]() {
    found = true;
    return WalkResult::interrupt();
  };
  root->walk<WalkOrder::PreOrder>([&](Operation *op) -> WalkResult {
    if (isDeclaredTwoState(getSemanticType(op)) ||
        isa<semantic::SVStringLiteralOp, semantic::SVNullLiteralOp,
            semantic::SVUnaryExpressionOp, semantic::SVInsideExpressionOp>(op))
      return WalkResult::skip();
    if (auto bin = dyn_cast<semantic::SVBinaryExpressionOp>(op);
        bin && !isShiftOp(bin.getOperatorKind()))
      return WalkResult::skip();
    if (auto assign = dyn_cast<semantic::SVAssignmentExpressionOp>(op)) {
      SmallVector<Operation *> ch = getChildren(assign);
      size_t rhs = assign.getHasTimingControl() ? 2 : 1;
      return (rhs < ch.size() && mayProduceZ(ch[rhs], localScope))
                 ? hit()
                 : WalkResult::skip();
    }
    if (auto cond = dyn_cast<semantic::SVConditionalExpressionOp>(op)) {
      SmallVector<Operation *> ch = getChildren(cond);
      size_t c = cond.getConditionCount();
      return (ch.size() != c + 2 || mayProduceZ(ch[c], localScope) ||
              mayProduceZ(ch[c + 1], localScope))
                 ? hit()
                 : WalkResult::skip();
    }
    if (isa<semantic::SVElementSelectExpressionOp,
            semantic::SVRangeSelectExpressionOp,
            semantic::SVMemberAccessExpressionOp>(op)) {
      SmallVector<Operation *> ch = getChildren(op);
      return (!ch.empty() && mayProduceZ(ch.front(), localScope))
                 ? hit()
                 : WalkResult::skip();
    }
    for (StringRef attr : {StringRef("two_state_pattern"),
                           StringRef(elaboratedConstantAttrName)})
      if (auto s = op->getAttrOfType<StringAttr>(attr))
        return hasHighZ(s.getValue()) ? hit() : WalkResult::skip();
    if (getLiteralZ(op) || (isa<semantic::SVEmptyArgumentExpressionOp>(op) &&
                            !placeholderResult.isNoZ()))
      return hit();
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op)) {
      if (call.getIsSystemCall()) {
        StringRef n = call.getCalleeName();
        if (llvm::is_contained({"$bits", "$clog2", "$time", "$stime",
                                "$realtime", "$random", "$urandom",
                                "$urandom_range", "$isunknown", "$countones",
                                "$onehot", "$onehot0", "$countdrivers"},
                               n))
          return WalkResult::skip();
        return llvm::is_contained({"$signed", "$unsigned", "$sampled", "$past"},
                                  n)
                   ? WalkResult::advance()
                   : hit();
      }
      SymbolRefAttr ref = call.getReferencedSymbolAttr();
      auto callee = ref ? dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
                              symbols.lookup(ref.getLeafReference().getValue()))
                        : semantic::SVSubroutineSymbolOp{};
      return (!callee || subroutineMayProduceZ(callee)) ? hit()
                                                        : WalkResult::advance();
    }
    if (auto path = getReferencedPath(op)) {
      auto ref = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      Operation *sym =
          ref ? symbols.lookup(ref.getLeafReference().getValue()) : nullptr;
      if (sym && localScope && localScope->isProperAncestor(sym))
        return WalkResult::advance();
      if (isa_and_nonnull<semantic::SVParameterSymbolOp>(sym))
        return getLiteralZ(sym) ? hit() : WalkResult::advance();
      auto src = op->getAttrOfType<StringAttr>(clockingSourcePathAttrName);
      if (signalMayHoldZ(src ? src.getValue() : *path))
        return hit();
    }
    return WalkResult::advance();
  });
  return found;
}

bool HighZMasks::subroutineMayProduceZ(semantic::SVSubroutineSymbolOp callee) {
  if (!callee)
    return true;
  if (auto it = subroutineMemo.find(callee); it != subroutineMemo.end())
    return it->second;
  if (callee.getIsDpiImport().value_or(false))
    return subroutineMemo[callee] = true;
  if (!visitingSubroutines.insert(callee).second) {
    hitCycle = true;
    return false;
  }
  bool saved = std::exchange(hitCycle, false);
  bool result = mayProduceZ(callee, callee);
  visitingSubroutines.erase(callee);
  bool cycle = hitCycle;
  hitCycle = saved || cycle;
  if (result || !cycle)
    subroutineMemo[callee] = result;
  return result;
}

bool HighZMasks::netMayHoldZ(
    const DescriptorInfo &desc,
    std::optional<std::pair<uint64_t, uint64_t>> slice) {
  uint64_t netId = desc.id;
  if (!visitingNets.insert(netId).second) {
    hitCycle = true;
    return true;
  }
  auto finish = [&](bool r) {
    visitingNets.erase(netId);
    return r;
  };
  if (netKinds.contains(netId)) {
    uint64_t group = switchGroups.getLeaderValue(netId);
    if (clockedGroups.contains(group))
      return finish(true);
    if (auto it = forcedNetGroupExprs.find(group);
        it != forcedNetGroupExprs.end() &&
        llvm::any_of(it->second, [&](Operation *e) { return mayProduceZ(e); }))
      return finish(true);
  }
  if (isSelfHeld(desc.netKind))
    return finish(false);
  auto totalW = analysis::getSimulationStorageBitWidth(desc.type);
  if (!totalW || *totalW == 0)
    return finish(true);
  uint64_t low = desc.viewOffset + (slice ? slice->first : 0);
  uint64_t width = slice ? slice->second : *totalW;

  auto isAlwaysOn = [&](const HighZNetDriverSpan &span) -> bool {
    StringRef prim = getPrimitiveName(span.unit);
    if (prim == "pullup" || prim == "pulldown")
      return true;
    if (span.strength0 == sim::Strength::HighZ ||
        span.strength1 == sim::Strength::HighZ)
      return false;
    if (isa<semantic::SVPrimitiveInstanceSymbolOp>(span.unit))
      return !isTristateOrMos(span.unit);
    Operation *val = getDriverValue(span.unit);
    if (!val)
      return false;
    HighZMaskResult saved =
        std::exchange(placeholderResult, HighZMaskResult::noZ());
    bool mayZ = false;
    if (auto conn = dyn_cast<semantic::SVPortConnectionOp>(span.unit);
        conn && conn.getDirection() == semantic::SVArgumentDirection::Out) {
      if (Operation *in = getSingleRegionRoot(conn.getInternal()))
        mayZ = mayProduceZ(in);
      else if (auto p = conn.getInternalPath())
        mayZ = signalMayHoldZ(*p);
      if (mayZ)
        placeholderResult = HighZMaskResult::unknown("placeholder");
    }
    if (!mayZ)
      mayZ = mayProduceZ(val);
    placeholderResult = std::move(saved);
    return !mayZ;
  };

  if (!staticConn && topology.design)
    staticConn.emplace(topology.design, /*includeSwitches=*/false);
  if (!staticConn)
    return finish(true);
  DenseMap<const HighZNetDriverSpan *, bool> spanOk;
  for (uint64_t bit = 0; bit != width; ++bit) {
    bool covered = false;
    analysis::NetBit self{netId, low + bit};
    ArrayRef<analysis::NetBit> members = staticConn->getComponent(self);
    if (members.empty())
      members = self;
    for (analysis::NetBit m : members) {
      if (auto k = netKinds.find(m.net);
          k != netKinds.end() && isSelfHeld(k->second)) {
        covered = true;
        break;
      }
      if (auto it = directNetDrivers.find(m.net); it != directNetDrivers.end())
        for (const HighZNetDriverSpan *s : it->second)
          if (m.offset >= s->offset && m.offset < s->offset + s->width) {
            auto [e, ins] = spanOk.try_emplace(s, false);
            if (ins)
              e->second = isAlwaysOn(*s);
            if (e->second) {
              covered = true;
              break;
            }
          }
      if (covered)
        break;
    }
    if (!covered)
      return finish(true);
  }
  return finish(false);
}

bool HighZMasks::signalMayHoldZ(
    StringRef path, std::optional<std::pair<uint64_t, uint64_t>> slice) {
  indexSignals();
  StringRef name = getNetName(path);
  if (!slice)
    if (auto it = signalMemo.find(name); it != signalMemo.end())
      return it->second;
  auto desc = descriptors.find(path);
  if (desc == descriptors.end())
    desc = descriptors.find(name);
  if (desc == descriptors.end())
    return true;
  if (desc->second.kind == DescriptorInfo::Kind::Net) {
    bool saved = std::exchange(hitCycle, false);
    bool r = netMayHoldZ(desc->second, slice);
    bool cycle = hitCycle;
    hitCycle = saved || cycle;
    if (!slice && (!r || !cycle) && visitingVars.empty() &&
        visitingNets.empty() && visitingSubroutines.empty())
      signalMemo[name] = r;
    return r;
  }
  // Uninitialized variables start at x, never z (IEEE 1800-2023 6.8).
  if (!visitingVars.insert(name).second) {
    hitCycle = true;
    return false;
  }
  bool saved = std::exchange(hitCycle, false);
  bool r = varOpaqueWrite.contains(name);
  if (!r)
    if (auto it = varWriteExprs.find(name); it != varWriteExprs.end())
      r = llvm::any_of(it->second, [&](Operation *e) { return mayProduceZ(e); });
  if (!r)
    if (auto it = varWritePaths.find(name); it != varWritePaths.end())
      r = llvm::any_of(it->second,
                       [&](const std::string &s) { return signalMayHoldZ(s); });
  visitingVars.erase(name);
  bool cycle = hitCycle;
  hitCycle = saved || cycle;
  if (r || !cycle)
    signalMemo[name] = r;
  return r;
}

//===----------------------------------------------------------------------===//
// Exact mask from driver form
//===----------------------------------------------------------------------===//

HighZMaskResult HighZMasks::getSignalMask(StringRef path) {
  return signalMayHoldZ(path) ? HighZMaskResult::unknown("'" + Twine(path) + "'")
                              : HighZMaskResult::noZ();
}

HighZMaskResult HighZMasks::getMask(Operation *expr) {
  if (!expr)
    return HighZMaskResult::noZ();
  if (created > maxOperations)
    return HighZMaskResult::unknown("this expression");
  Type type = getSemanticType(expr);
  if (isDeclaredTwoState(type))
    return HighZMaskResult::noZ();
  if (isa<semantic::SVStreamingConcatenationExpressionOp>(expr))
    return mayProduceZ(expr) ? HighZMaskResult::unknown("this expression")
                             : HighZMaskResult::noZ();

  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(expr)) {
    SmallVector<Operation *> ch = getChildren(expr);
    bool packed = !isa<semantic::SVMemberAccessExpressionOp>(expr) ||
                  expr->hasAttr("field_ordinal");
    if (ch.empty() || !packed || !getWidth(ch.front()))
      return mayProduceZ(expr) ? HighZMaskResult::unknown(describeSource(expr))
                               : HighZMaskResult::noZ();
    if (auto bp = getReferencedPath(ch.front());
        bp && (descriptors.contains(*bp) ||
               descriptors.contains(getNetName(*bp))))
      if (auto win = getStaticSelectWindow(expr))
        return signalMayHoldZ(*bp, *win)
                   ? HighZMaskResult::unknown("'" + Twine(*bp) + "'")
                   : HighZMaskResult::noZ();
    HighZMaskResult base = getMask(ch.front());
    if (!base.isExact())
      return base;
    if (!isa<semantic::SVMemberAccessExpressionOp>(expr) &&
        !getStaticSelectWindow(expr) &&
        !llvm::all_of(ArrayRef(ch).drop_front(),
                      [&](Operation *b) { return isConstantOp(b, symbols); }))
      return HighZMaskResult::unknown("this expression");
    SmallVector<Operation *> ops{base.mask};
    for (Operation *o : ArrayRef(ch).drop_front())
      ops.push_back(copy(o));
    return HighZMaskResult::exact(rebuild(expr, ops));
  }

  std::optional<unsigned> width = getWidth(expr);
  auto spelled = [&](StringRef s) -> HighZMaskResult {
    if (!hasHighZ(s))
      return HighZMaskResult::noZ();
    if (!width || *width == 0)
      return HighZMaskResult::unknown("this expression");
    FailureOr<ParsedConstant> p =
        parseSVInteger(s, *width, getSemanticLocation(expr));
    if (failed(p))
      return HighZMaskResult::unknown("this expression");
    APInt bits = p->unknown & p->value;
    return bits.isZero() ? HighZMaskResult::noZ()
                         : HighZMaskResult::exact(constant(expr, type, bits));
  };
  for (StringRef attr : {StringRef("two_state_pattern"),
                         StringRef(elaboratedConstantAttrName)})
    if (auto s = expr->getAttrOfType<StringAttr>(attr))
      return spelled(s.getValue());
  if (isa<semantic::SVIntegerLiteralOp,
          semantic::SVUnbasedUnsizedIntegerLiteralOp>(expr))
    return getLiteralZ(expr) ? spelled(*getLiteralZ(expr))
                             : HighZMaskResult::noZ();
  if (isa<semantic::SVStringLiteralOp, semantic::SVNullLiteralOp,
          semantic::SVUnaryExpressionOp, semantic::SVInsideExpressionOp>(expr))
    return HighZMaskResult::noZ();
  if (!width || *width == 0)
    return mayProduceZ(expr) ? HighZMaskResult::unknown(describeSource(expr))
                             : HighZMaskResult::noZ();

  SmallVector<Operation *> ch = getChildren(expr);
  if (auto cond = dyn_cast<semantic::SVConditionalExpressionOp>(expr)) {
    size_t c = cond.getConditionCount();
    if (ch.size() != c + 2)
      return mayProduceZ(expr) ? HighZMaskResult::unknown("this expression")
                               : HighZMaskResult::noZ();
    HighZMaskResult yes = getMask(ch[c]), no = getMask(ch[c + 1]);
    if (yes.isUnknown())
      return yes;
    if (no.isUnknown())
      return no;
    if (yes.isNoZ() && no.isNoZ())
      return HighZMaskResult::noZ();
    if (llvm::any_of(cond.getConditionPatternFlags(),
                     [](int64_t f) { return f != 0; }))
      return HighZMaskResult::unknown("this expression");
    SmallVector<Operation *> ops;
    for (Operation *k : ArrayRef(ch).take_front(c))
      ops.push_back(copy(k));
    ops.push_back(orZero(yes.mask, ch[c]));
    ops.push_back(orZero(no.mask, ch[c + 1]));
    return HighZMaskResult::exact(rebuild(expr, ops));
  }

  auto combine = [&](function_ref<bool(size_t)> isKey) -> HighZMaskResult {
    SmallVector<Operation *> ops;
    bool any = false;
    for (auto [i, e] : llvm::enumerate(ch)) {
      if (isKey(i) || !getWidth(e)) {
        if (!isKey(i) && mayProduceZ(e))
          return HighZMaskResult::unknown(describeSource(e));
        ops.push_back(copy(e));
        continue;
      }
      HighZMaskResult part = getMask(e);
      if (part.isUnknown())
        return part;
      any |= part.isExact();
      ops.push_back(orZero(part.mask, e));
    }
    return any ? HighZMaskResult::exact(rebuild(expr, ops))
               : HighZMaskResult::noZ();
  };
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp>(expr))
    return combine([](size_t) { return false; });
  if (auto p = dyn_cast<semantic::SVStructuredAssignmentPatternExpressionOp>(
          expr)) {
    uint64_t lo = p.getMemberSetterCount() + p.getTypeSetterCount();
    uint64_t hi = lo + 2 * p.getIndexSetterCount();
    return combine([&](size_t i) { return i >= lo && i < hi && !((i - lo) & 1); });
  }
  if (isa<semantic::SVReplicationExpressionOp,
          semantic::SVReplicatedAssignmentPatternExpressionOp>(expr) &&
      ch.size() == 2) {
    HighZMaskResult in = getMask(ch[1]);
    return in.isExact()
               ? HighZMaskResult::exact(rebuild(expr, {copy(ch[0]), in.mask}))
               : in;
  }
  if (isa<semantic::SVConversionExpressionOp>(expr) && ch.size() == 1) {
    if (!getWidth(ch.front()))
      return mayProduceZ(ch.front())
                 ? HighZMaskResult::unknown(describeSource(ch.front()))
                 : HighZMaskResult::noZ();
    HighZMaskResult in = getMask(ch.front());
    return in.isExact() ? HighZMaskResult::exact(rebuild(expr, {in.mask})) : in;
  }
  if (auto bin = dyn_cast<semantic::SVBinaryExpressionOp>(expr)) {
    if (!isShiftOp(bin.getOperatorKind()) || ch.size() != 2)
      return HighZMaskResult::noZ();
    HighZMaskResult lhs = getMask(ch[0]);
    if (!lhs.isExact())
      return lhs;
    return isConstantOp(ch[1], symbols)
               ? HighZMaskResult::exact(rebuild(expr, {lhs.mask, copy(ch[1])}))
               : HighZMaskResult::unknown("this expression");
  }
  if (isa<semantic::SVEmptyArgumentExpressionOp>(expr))
    return placeholderResult.isExact()
               ? HighZMaskResult::exact(copy(placeholderResult.mask))
               : placeholderResult;
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expr)) {
    if (call.getIsSystemCall() &&
        llvm::is_contained({"$signed", "$unsigned"}, call.getCalleeName()) &&
        ch.size() == 1) {
      HighZMaskResult in = getMask(ch.front());
      return in.isExact() ? HighZMaskResult::exact(rebuild(expr, {in.mask}))
                          : in;
    }
    if (!mayProduceZ(expr))
      return HighZMaskResult::noZ();
    return call.getIsSystemCall()
               ? HighZMaskResult::unknown("this expression")
               : HighZMaskResult::unknown("function '" +
                                          Twine(call.getCalleeName()) + "'");
  }
  if (auto path = getReferencedPath(expr)) {
    if (auto ref = expr->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
      if (auto p = dyn_cast_or_null<semantic::SVParameterSymbolOp>(
              symbols.lookup(ref.getLeafReference().getValue())))
        return getLiteralZ(p) ? spelled(*getLiteralZ(p))
                              : HighZMaskResult::noZ();
    if (auto src = expr->getAttrOfType<StringAttr>(clockingSourcePathAttrName))
      return getSignalMask(src.getValue());
    return getSignalMask(*path);
  }
  return mayProduceZ(expr) ? HighZMaskResult::unknown(describeSource(expr))
                           : HighZMaskResult::noZ();
}

//===----------------------------------------------------------------------===//
// Drivers
//===----------------------------------------------------------------------===//

Operation *HighZMasks::getDriverValue(Operation *driver) {
  if (isa<semantic::SVNetSymbolOp>(driver)) {
    auto values = getNetInitializerExpressions(driver);
    return values.size() == 1 ? values.front() : nullptr;
  }
  Operation *root = nullptr;
  if (auto conn = dyn_cast<semantic::SVPortConnectionOp>(driver)) {
    root = getSingleRegionRoot(conn.getActual());
    if (conn.getDirection() == semantic::SVArgumentDirection::In)
      return root;
  } else if (isa<semantic::SVContinuousAssignSymbolOp>(driver)) {
    for (Operation *c : getChildren(driver))
      if (isa<semantic::SVAssignmentExpressionOp>(c))
        root = c;
  }
  auto assign = dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(root);
  auto ch = assign ? getChildren(assign) : SmallVector<Operation *>{};
  return ch.size() == 2 && !assign.getHasTimingControl() ? ch[1] : nullptr;
}

HighZMaskResult HighZMasks::analyzeDriver(Operation *driver) {
  Operation *value = getDriverValue(driver);
  if (!value)
    return HighZMaskResult::noZ();
  HighZMaskResult saved =
      std::exchange(placeholderResult, HighZMaskResult::noZ());
  if (auto conn = dyn_cast<semantic::SVPortConnectionOp>(driver);
      conn && conn.getDirection() == semantic::SVArgumentDirection::Out) {
    if (Operation *in = getSingleRegionRoot(conn.getInternal()))
      placeholderResult = getMask(in);
    else if (auto p = conn.getInternalPath())
      placeholderResult = getSignalMask(*p);
  }
  HighZMaskResult result = getMask(value);
  placeholderResult = std::move(saved);
  if (result.isExact() &&
      !purity.isPureExpression(
          result.mask, [&](Operation *ref, Operation *decl, bool) {
            return canWaitForRead(ref, decl, descriptors);
          }))
    return HighZMaskResult::unknown("this expression");
  return result;
}

void HighZMasks::attachMask(Operation *driver, Operation *mask) {
  Operation *value = getDriverValue(driver);
  assert(value && mask && "attachMask requires driver value and exact mask");
  auto holder = create<semantic::SVHighZValueExpressionOp>(
      value, getSemanticType(value), {}, {});
  holder->moveBefore(value);
  Block &body = holder->getRegion(0).front();
  value->moveBefore(&body, body.end());
  mask->moveBefore(&body, body.end());
}

} // namespace talos::simlowering
