//===- HighZMasks.cpp - The high-impedance bits of two-state drivers ------===//

#include "HighZMasks.h"

#include "CaseChecks.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::simlowering {

static constexpr uint64_t maxOperations = 1u << 16;

static std::optional<StringRef> getReferencedPath(Operation *op) {
  if (auto n = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return n.getReferencedPath();
  if (auto n = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return n.getReferencedPath();
  return std::nullopt;
}

static Type getSemanticType(Operation *op) {
  auto t = op ? op->getAttrOfType<TypeAttr>("semantic_type") : TypeAttr{};
  return t ? t.getValue() : Type{};
}

static std::optional<unsigned> getWidth(Operation *expr) {
  Type st = getSemanticType(expr);
  if (!st || isa<semantic::VoidType>(st))
    return std::nullopt;
  FailureOr<Type> norm = queryNormalizedSemanticType(expr);
  Type scalar = succeeded(norm) ? sim::getPackedScalarType(*norm) : Type{};
  return scalar ? sim::getPackedWidth(scalar) : std::nullopt;
}

static NamedAttrList copyLocationAttrs(Operation *source, Type type) {
  NamedAttrList attrs;
  for (StringRef k : {"node_id", "source_file", "source_line", "source_column",
                      "source_range"})
    if (Attribute v = source->getAttr(k))
      attrs.set(k, v);
  attrs.set("semantic_type", TypeAttr::get(type));
  return attrs;
}

/// Strictly two-state SystemVerilog types (IEEE 1800-2023 6.11) cannot hold z.
static bool isDeclaredTwoState(Type type) {
  if (!type)
    return false;
  return TypeSwitch<Type, bool>(type)
      .Case<semantic::IntegralType>([](auto i) {
        using F = semantic::SVIntegralFlavor;
        return llvm::is_contained(
            {F::Bit, F::ShortInt, F::Int, F::LongInt, F::Byte}, i.getFlavor());
      })
      .Case<semantic::RangedPackedArrayType, semantic::RangedUnpackedArrayType,
            semantic::PackedArrayType, semantic::UnpackedArrayType,
            semantic::DynArrayType, semantic::QueueType,
            semantic::OpenArrayType, semantic::AssocArrayType>(
          [](auto a) { return isDeclaredTwoState(a.getElementType()); })
      .Case<semantic::EnumType>(
          [](auto e) { return isDeclaredTwoState(e.getBaseType()); })
      .Case<semantic::SourceAggregateType>([](auto s) {
        return !s.getFields().empty() &&
               llvm::all_of(s.getFields(), [](Attribute a) {
                 auto d = dyn_cast<DictionaryAttr>(a);
                 auto t = d ? d.getAs<TypeAttr>("type") : TypeAttr{};
                 return t && isDeclaredTwoState(t.getValue());
               });
      })
      .Case<semantic::PackedStructType, semantic::UnpackedStructType,
            semantic::PackedUnionType, semantic::UnpackedUnionType>(
          [](auto agg) {
            DictionaryAttr f = agg.getFields();
            return !f.empty() && llvm::all_of(f, [](NamedAttribute a) {
              auto t = dyn_cast<TypeAttr>(a.getValue());
              return t && isDeclaredTwoState(t.getValue());
            });
          })
      .Case<semantic::RealType, semantic::RealtimeType, semantic::ShortRealType,
            semantic::StringType, semantic::EventType, semantic::ChandleType,
            semantic::ClassHandleType, semantic::VirtualInterfaceType,
            semantic::CovergroupHandleType, semantic::ProcessType,
            semantic::NullType, semantic::ObjectType, semantic::SemaphoreType,
            semantic::VPIHandleType, semantic::RandomStreamType,
            semantic::RandomStateType, semantic::ConstraintSetType,
            semantic::ScanStateType>([](auto) { return true; })
      .Default([](Type) { return false; });
}

static bool hasHighZ(StringRef s) {
  return s.find_first_of("zZ?") != StringRef::npos;
}

static bool isSelfHeld(sim::NetResolutionKind kind) {
  using K = sim::NetResolutionKind;
  return llvm::is_contained(
      {K::Tri0, K::Tri1, K::Supply0, K::Supply1, K::TriReg}, kind);
}

static std::optional<StringRef> getLiteralZ(Operation *op) {
  if (!op || isa<semantic::SVStringLiteralOp, semantic::SVRealLiteralOp,
                 semantic::SVTimeLiteralOp>(op))
    return std::nullopt;
  for (StringRef attr : {StringRef("two_state_pattern"),
                         StringRef(elaboratedConstantAttrName),
                         StringRef("constant_value"),
                         StringRef("unbased_literal_spelling")})
    if (auto s = op->getAttrOfType<StringAttr>(attr);
        s && hasHighZ(s.getValue()))
      return s.getValue();
  return std::nullopt;
}

static Operation *unwrapOutputArg(Operation *arg) {
  if (auto assign = dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(arg)) {
    SmallVector<Operation *> ch = getChildren(assign);
    if (ch.size() == 2 && isa<semantic::SVEmptyArgumentExpressionOp>(ch[1]))
      return ch.front();
  }
  return arg;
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

static std::optional<bool>
getConstantScalarBit(Operation *expr,
                     const llvm::StringMap<Operation *> &symbols) {
  while (expr) {
    if (expr->hasAttr("two_state_pattern"))
      return std::nullopt;
    std::optional<StringRef> s = getElaboratedConstantSpelling(expr);
    if (!s)
      if (auto ref = expr->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
        if (auto sym = dyn_cast_or_null<semantic::SVParameterSymbolOp>(
                symbols.lookup(ref.getLeafReference().getValue()));
            sym && !sym->hasAttr("two_state_pattern"))
          if (auto cv = sym->getAttrOfType<StringAttr>("constant_value"))
            s = cv.getValue();
    if (s) {
      unsigned w = getWidth(expr).value_or(1);
      auto p = w ? parseSVInteger(*s, w, getSemanticLocation(expr))
                 : FailureOr<ParsedConstant>(failure());
      return succeeded(p) && p->unknown.isZero()
                 ? std::optional<bool>(p->value[0])
                 : std::nullopt;
    }
    SmallVector<Operation *> ch = isa<semantic::SVConversionExpressionOp>(expr)
                                      ? getChildren(expr)
                                      : SmallVector<Operation *>{};
    expr = ch.size() == 1 ? ch.front() : nullptr;
  }
  return std::nullopt;
}

static void
forEachDataBitRange(Type type, uint64_t offset,
                    function_ref<bool(uint64_t low, uint64_t width)> visit) {
  if (auto w = sim::getPackedWidth(type)) {
    if (*w)
      visit(offset, *w);
    return;
  }
  if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type)) {
    for (unsigned i = 0, n = sim::getAggregateNumElements(type); i != n; ++i)
      if (auto sub = sim::getAggregateProvenanceSubelement(type, i))
        forEachDataBitRange(sim::getAggregateElementType(type, i),
                            offset + sub->first, visit);
    return;
  }
  if (auto w = analysis::getSimulationStorageBitWidth(type); w && *w)
    visit(offset, *w);
}

static std::string describeSource(Operation *expr) {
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

HighZMasks::HighZMasks(semantic::SVRootSymbolOp semanticRoot,
                       const llvm::StringMap<Operation *> &symbols,
                       const llvm::StringMap<DescriptorInfo> &descriptors,
                       bool enableVPIWrites)
    : semanticRoot(semanticRoot), symbols(symbols), descriptors(descriptors),
      purity(
          [&symbols](SymbolRefAttr ref) {
            return symbols.lookup(ref.getLeafReference().getValue());
          },
          readsRetainedStorage, caseCannotReport),
      enableVPIWrites(enableVPIWrites), builder(semanticRoot.getContext()) {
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
  ++created;
  llvm::SmallString<64> digits;
  value.toStringUnsigned(digits, 2);
  NamedAttrList attrs = copyLocationAttrs(source, type);
  attrs.set("constant_value", builder.getStringAttr(Twine(value.getBitWidth()) +
                                                    "'b" + digits.str()));
  auto op = semantic::SVIntegerLiteralOp::create(
      builder, source->getLoc(), TypeRange{}, ValueRange{}, attrs.getAttrs());
  op->getRegion(0).emplaceBlock();
  return op;
}

Operation *HighZMasks::orZero(Operation *mask, Operation *source) {
  return mask ? mask
              : constant(source, getSemanticType(source),
                         APInt::getZero(getWidth(source).value_or(1)));
}

//===----------------------------------------------------------------------===//
// Design-level z-source decision (single place)
//===----------------------------------------------------------------------===//

bool HighZMasks::subtreeHasZSource(Operation *root, bool inPattern) {
  if (!root)
    return false;
  if (auto inst = dyn_cast<semantic::SVInstanceSymbolOp>(root);
      inst && inst.getIsUninstantiated().value_or(false))
    return false;
  if (isa<semantic::SVConstantPatternOp, semantic::SVWildcardPatternOp,
          semantic::SVVariablePatternOp, semantic::SVTaggedPatternOp,
          semantic::SVStructurePatternOp>(root) ||
      root->hasTrait<talos::ir::OpTrait::CoverageBinNode>())
    inPattern = true;
  if (auto c = dyn_cast<semantic::SVCaseStatementOp>(root)) {
    auto layout = c.getLayout();
    if (!layout || subtreeHasZSource(layout->selector(), inPattern))
      return true;
    for (uint64_t i = 0, n = layout->itemCount(); i != n; ++i)
      if (llvm::any_of(layout->labels(i), [&](Operation *l) {
            return subtreeHasZSource(l, true);
          }))
        return true;
    return llvm::any_of(layout->statements(), [&](Operation *s) {
      return subtreeHasZSource(s, inPattern);
    });
  }
  if (auto pc = dyn_cast<semantic::SVPatternCaseStatementOp>(root)) {
    auto layout = pc.getLayout();
    if (!layout || subtreeHasZSource(layout->selector(), inPattern))
      return true;
    for (uint64_t i = 0, n = layout->itemCount(); i != n; ++i)
      if (subtreeHasZSource(layout->pattern(i), true) ||
          subtreeHasZSource(layout->filter(i), inPattern))
        return true;
    return llvm::any_of(layout->statements(), [&](Operation *s) {
      return subtreeHasZSource(s, inPattern);
    });
  }
  if (auto bin = dyn_cast<semantic::SVBinaryExpressionOp>(root);
      bin &&
      (bin.getOperatorKind() == semantic::SVBinaryOperator::WildcardEquality ||
       bin.getOperatorKind() ==
           semantic::SVBinaryOperator::WildcardInequality)) {
    SmallVector<Operation *> ch = getChildren(bin);
    return (!ch.empty() && subtreeHasZSource(ch[0], inPattern)) ||
           (ch.size() > 1 && subtreeHasZSource(ch[1], true));
  }
  if (isa<semantic::SVInsideExpressionOp>(root)) {
    SmallVector<Operation *> ch = getChildren(root);
    return (!ch.empty() && subtreeHasZSource(ch[0], inPattern)) ||
           llvm::any_of(ArrayRef(ch).drop_front(), [&](Operation *o) {
             return subtreeHasZSource(o, true);
           });
  }
  if (isa<semantic::SVHighZValueExpressionOp>(root)) {
    SmallVector<Operation *> ch = getChildren(root);
    return !ch.empty() && subtreeHasZSource(ch[0], inPattern);
  }

  // Form 1: z or ? literal outside case items and patterns.
  if (!inPattern && getLiteralZ(root))
    return true;
  // Form 2: gate or switch primitive that can release (28.6-28.8).
  if (auto prim = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(root)) {
    auto nameAttr = prim->getAttrOfType<StringAttr>("primitive_name");
    StringRef name = nameAttr ? nameAttr.getValue() : StringRef{};
    SmallVector<Operation *> t = getChildren(prim);
    llvm::erase_if(t, [](Operation *op) {
      return isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(op);
    });
    if (llvm::is_contained(
            {"bufif1", "notif1", "nmos", "rnmos", "tranif1", "rtranif1"},
            name) &&
        (t.size() < 3 || getConstantScalarBit(t.back(), symbols) != true))
      return true;
    if (llvm::is_contained(
            {"bufif0", "notif0", "pmos", "rpmos", "tranif0", "rtranif0"},
            name) &&
        (t.size() < 3 || getConstantScalarBit(t.back(), symbols) != false))
      return true;
    if ((name == "cmos" || name == "rcmos") &&
        (t.size() < 4 ||
         (getConstantScalarBit(t[t.size() - 2], symbols) != true &&
          getConstantScalarBit(t.back(), symbols) != false)))
      return true;
  }
  // Form 5: DPI import/export or VPI write of a 4-state value.
  if (auto sub = dyn_cast<semantic::SVSubroutineSymbolOp>(root)) {
    if (sub.getIsDpiImport().value_or(false)) {
      if (auto st =
              dyn_cast_or_null<semantic::SubroutineType>(getSemanticType(sub)))
        if (auto ft = dyn_cast<FunctionType>(st.getSignature()))
          for (Type r : ft.getResults())
            if (!isa<semantic::VoidType>(r) && !isDeclaredTwoState(r))
              return true;
      for (Operation *c : getChildren(sub))
        if (auto f = dyn_cast<semantic::SVFormalArgumentSymbolOp>(c);
            f && f.getDirection() != semantic::SVArgumentDirection::In &&
            !isDeclaredTwoState(getSemanticType(f)))
          return true;
    }
    if (sub.getDpiExportCIdentifierAttr())
      for (Operation *c : getChildren(sub))
        if (auto f = dyn_cast<semantic::SVFormalArgumentSymbolOp>(c);
            f && f.getDirection() != semantic::SVArgumentDirection::Out &&
            !isDeclaredTwoState(getSemanticType(f)))
          return true;
  }
  if (enableVPIWrites &&
      isa<semantic::SVVariableSymbolOp, semantic::SVNetSymbolOp>(root) &&
      !isDeclaredTwoState(getSemanticType(root)))
    return true;
  // Form 6: $readmem*, $fscanf, $sscanf, $fread, $value$plusargs of 4-state,
  // or user-defined VPI system task call on a 4-state argument.
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(root)) {
    SmallVector<Operation *> args = getChildren(call);
    auto is4s = [](Operation *arg) {
      return !isDeclaredTwoState(getSemanticType(unwrapOutputArg(arg)));
    };
    if (call.getIsSystemCall()) {
      StringRef n = call.getCalleeName();
      if ((n == "$readmemb" || n == "$readmemh" || n == "$value$plusargs") &&
          args.size() >= 2 && is4s(args[1]))
        return true;
      if ((n == "$sreadmemb" || n == "$sreadmemh" || n == "$fread") &&
          !args.empty() && is4s(args[0]))
        return true;
      if ((n == "$fscanf" || n == "$sscanf") && args.size() > 2 &&
          llvm::any_of(ArrayRef(args).drop_front(2), is4s))
        return true;
    }
    if (sim::has<sim::metadata::VpiCallSite>(call) && llvm::any_of(args, is4s))
      return true;
  }

  for (Region &region : root->getRegions())
    for (Block &block : region)
      for (Operation &child : block)
        if (subtreeHasZSource(&child, inPattern))
          return true;
  return false;
}

/// Single place deciding whether the design contains any possible source of z:
/// 1. a z or ? literal outside of case items and patterns;
/// 2. a gate or switch that can release (including highz0/highz1 strengths);
/// 3. an undriven or partly driven 4-state net;
/// 4. a resolution function with z;
/// 5. DPI or VPI writes of 4-state values;
/// 6. $readmem*, $fscanf, $sscanf, $fread, or $value$plusargs of a 4-state
/// value.
bool HighZMasks::designHasZSource() {
  if (cachedDesignHasZ)
    return *cachedDesignHasZ;

  // Forms 1, 2 (primitives), 5 (DPI & VPI), and 6 (system calls).
  if (subtreeHasZSource(semanticRoot))
    return *(cachedDesignHasZ = true);

  // Form 2 (highz0 / highz1 drive strengths).
  if (llvm::any_of(topology.driverSpans, [](const HighZNetDriverSpan &s) {
        return s.strength0 == sim::Strength::HighZ ||
               s.strength1 == sim::Strength::HighZ;
      }))
    return *(cachedDesignHasZ = true);

  if (!topology.design)
    return *(cachedDesignHasZ = false);

  // Form 4 (resolution function with z).
  for (auto net : topology.design.getBody().getOps<sim::SimNetDeclOp>()) {
    auto resSym = sim::get<sim::metadata::ResolutionFunctionSymbol>(net);
    auto resPath = sim::get<sim::metadata::ResolutionFunctionPath>(net);
    if (!resSym && !resPath)
      continue;
    Operation *fn =
        resSym ? symbols.lookup(resSym.getLeafReference().getValue()) : nullptr;
    if (!fn || subtreeHasZSource(fn))
      return *(cachedDesignHasZ = true);
  }

  // Form 3 (undriven or partly driven 4-state net).
  DenseMap<uint64_t, bool> netIsTwoState;
  auto recordNet = [&](StringRef path, Type type) {
    if (auto it = descriptors.find(path);
        it != descriptors.end() &&
        it->second.kind == DescriptorInfo::Kind::Net) {
      bool ts = isDeclaredTwoState(type);
      auto [e, ins] = netIsTwoState.try_emplace(it->second.id, ts);
      if (!ins)
        e->second &= ts;
    }
  };
  semanticRoot->walk([&](semantic::SVNetSymbolOp net) {
    if (auto leaves = sim::get<sim::metadata::InterconnectLeaves>(net))
      for (auto leaf : leaves.getAsRange<sim::InterconnectLeafAttr>())
        recordNet(leaf.getPath().getValue(), leaf.getType());
    else
      recordNet(getHierarchyName(net), getSemanticType(net));
  });

  DenseMap<uint64_t, sim::NetResolutionKind> netKinds;
  DenseMap<uint64_t, SmallVector<std::pair<uint64_t, uint64_t>, 2>> drivers;
  for (const HighZNetDriverSpan &s : topology.driverSpans)
    if (s.reachable && s.reachable->second != 0)
      drivers[s.netId].push_back(*s.reachable);

  SmallVector<sim::SimNetDeclOp> nets;
  for (auto net : topology.design.getBody().getOps<sim::SimNetDeclOp>()) {
    netKinds[net.getId()] = net.getResolutionKind();
    auto ts = netIsTwoState.find(net.getId());
    bool twoState =
        ts != netIsTwoState.end()
            ? ts->second
            : (net.getVpiTypeAttr() && !net.getVpiTypeAttr().getIsFourState());
    if (twoState)
      continue;
    if (enableVPIWrites)
      return *(cachedDesignHasZ = true);
    if (!isSelfHeld(net.getResolutionKind()) &&
        !sim::has<sim::metadata::UserDefinedNet>(net))
      nets.push_back(net);
  }
  if (nets.empty())
    return *(cachedDesignHasZ = false);

  std::optional<analysis::NetConnectivityAnalysis> conn;
  auto covered = [&](analysis::NetBit b) {
    if (auto k = netKinds.find(b.net);
        k != netKinds.end() && isSelfHeld(k->second))
      return true;
    auto it = drivers.find(b.net);
    return it != drivers.end() &&
           llvm::any_of(it->second, [&](std::pair<uint64_t, uint64_t> r) {
             return b.offset >= r.first && b.offset < r.first + r.second;
           });
  };
  for (auto net : nets) {
    uint64_t id = net.getId();
    if (auto w = sim::getPackedWidth(net.getType()))
      if (auto it = drivers.find(id);
          it != drivers.end() &&
          llvm::any_of(it->second, [&](std::pair<uint64_t, uint64_t> r) {
            return r.first == 0 && r.second >= *w;
          }))
        continue;
    if (!conn)
      conn.emplace(topology.design, /*includeSwitches=*/true);
    bool uncovered = false;
    forEachDataBitRange(net.getType(), 0, [&](uint64_t low, uint64_t width) {
      for (uint64_t bit = 0; bit != width && !uncovered; ++bit) {
        analysis::NetBit self{id, low + bit};
        if (!covered(self) && !llvm::any_of(conn->getComponent(self), covered))
          uncovered = true;
      }
      return !uncovered;
    });
    if (uncovered)
      return *(cachedDesignHasZ = true);
  }
  return *(cachedDesignHasZ = false);
}

//===----------------------------------------------------------------------===//
// Exact mask from driver's own form
//===----------------------------------------------------------------------===//

HighZMasks::LocalMask HighZMasks::getLocalMask(Operation *expr) {
  using K = LocalMask::Kind;
  auto noZ = [] { return LocalMask{K::NoZ, nullptr, {}}; };
  auto opaque = [](const Twine &s) {
    return LocalMask{K::Opaque, nullptr, s.str()};
  };
  auto exact = [](Operation *m) { return LocalMask{K::Exact, m, {}}; };
  auto fallback = [](const Twine &s) {
    return LocalMask{K::Fallback, nullptr, s.str()};
  };

  if (!expr)
    return noZ();
  if (created > maxOperations)
    return fallback("this expression");
  Type type = getSemanticType(expr);
  if (isDeclaredTwoState(type) ||
      isa<semantic::SVStringLiteralOp, semantic::SVNullLiteralOp,
          semantic::SVRealLiteralOp, semantic::SVTimeLiteralOp,
          semantic::SVUnaryExpressionOp, semantic::SVInsideExpressionOp>(expr))
    return noZ();

  if (auto st =
          dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(expr)) {
    SmallVector<Operation *> ch = getChildren(expr);
    size_t idx = 0;
    bool anyOpaque = false;
    for (int64_t hasRange : st.getStreamWithFlags()) {
      idx += hasRange ? 1 : 0;
      if (idx < ch.size()) {
        LocalMask part = getLocalMask(ch[idx]);
        if (part.kind == K::Exact || part.kind == K::Fallback)
          return fallback("this expression");
        anyOpaque |= part.kind == K::Opaque;
      }
      ++idx;
    }
    return anyOpaque ? opaque("this expression") : noZ();
  }

  std::optional<unsigned> width = getWidth(expr);
  auto spelled = [&](StringRef s) -> LocalMask {
    if (!hasHighZ(s))
      return noZ();
    if (!width || !*width)
      return fallback("this expression");
    auto p = parseSVInteger(s, *width, getSemanticLocation(expr));
    if (failed(p))
      return fallback("this expression");
    APInt bits = p->unknown & p->value;
    return bits.isZero() ? noZ() : exact(constant(expr, type, bits));
  };
  for (StringRef attr :
       {StringRef("two_state_pattern"), StringRef(elaboratedConstantAttrName),
        StringRef(foldedConstantAttrName)})
    if (auto s = expr->getAttrOfType<StringAttr>(attr))
      return spelled(s.getValue());
  if (isa<semantic::SVIntegerLiteralOp,
          semantic::SVUnbasedUnsizedIntegerLiteralOp>(expr))
    return getLiteralZ(expr) ? spelled(*getLiteralZ(expr)) : noZ();

  SmallVector<Operation *> ch = getChildren(expr);
  auto tryRebuild = [&](ArrayRef<Operation *> ops,
                        const Twine &fb) -> LocalMask {
    return (width && *width) ? exact(rebuild(expr, ops)) : fallback(fb);
  };
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp>(expr)) {
    if (ch.empty())
      return opaque(describeSource(expr));
    LocalMask base = getLocalMask(ch.front());
    bool packed = !isa<semantic::SVMemberAccessExpressionOp>(expr) ||
                  expr->hasAttr("field_ordinal");
    if (!packed || !getWidth(ch.front()))
      return base.kind == K::NoZ
                 ? noZ()
                 : (base.kind == K::Opaque ? opaque(describeSource(expr))
                                           : fallback(describeSource(expr)));
    if (base.kind != K::Exact)
      return base;
    if (!isa<semantic::SVMemberAccessExpressionOp>(expr) &&
        !getStaticSelectWindow(expr) &&
        !llvm::all_of(ArrayRef(ch).drop_front(),
                      [&](Operation *b) { return isConstantOp(b, symbols); }))
      return fallback("this expression");
    SmallVector<Operation *> ops{base.mask};
    for (Operation *o : ArrayRef(ch).drop_front())
      ops.push_back(copy(o));
    return tryRebuild(ops, describeSource(expr));
  }
  if (auto cond = dyn_cast<semantic::SVConditionalExpressionOp>(expr)) {
    size_t c = cond.getConditionCount();
    if (ch.size() != c + 2)
      return opaque("this expression");
    LocalMask yes = getLocalMask(ch[c]), no = getLocalMask(ch[c + 1]);
    if (yes.kind == K::Fallback)
      return yes;
    if (no.kind == K::Fallback)
      return no;
    if (yes.kind == K::Exact || no.kind == K::Exact) {
      if (llvm::any_of(cond.getConditionPatternFlags(),
                       [](int64_t f) { return f != 0; }))
        return fallback("this expression");
      SmallVector<Operation *> ops;
      for (Operation *k : ArrayRef(ch).take_front(c))
        ops.push_back(copy(k));
      ops.push_back(orZero(yes.mask, ch[c]));
      ops.push_back(orZero(no.mask, ch[c + 1]));
      return tryRebuild(ops, "this expression");
    }
    return (yes.kind == K::Opaque || no.kind == K::Opaque)
               ? opaque("this expression")
               : noZ();
  }
  auto combine = [&](function_ref<bool(size_t)> isKey) -> LocalMask {
    SmallVector<Operation *> ops;
    bool anyExact = false, anyOpaque = false;
    for (auto [i, e] : llvm::enumerate(ch)) {
      if (isKey(i)) {
        ops.push_back(copy(e));
        continue;
      }
      LocalMask part = getLocalMask(e);
      if (part.kind == K::Fallback)
        return part;
      anyExact |= part.kind == K::Exact;
      anyOpaque |= part.kind == K::Opaque;
      if (width && *width) {
        if (!getWidth(e)) {
          if (part.kind == K::Exact)
            return fallback(describeSource(e));
          ops.push_back(copy(e));
        } else {
          ops.push_back(orZero(part.mask, e));
        }
      }
    }
    return anyExact ? tryRebuild(ops, "this expression")
                    : (anyOpaque ? opaque("this expression") : noZ());
  };
  if (isa<semantic::SVConcatenationExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp>(expr))
    return combine([](size_t) { return false; });
  if (auto p = dyn_cast<semantic::SVStructuredAssignmentPatternExpressionOp>(
          expr)) {
    uint64_t lo = p.getMemberSetterCount() + p.getTypeSetterCount();
    uint64_t hi = lo + 2 * p.getIndexSetterCount();
    return combine(
        [&](size_t i) { return i >= lo && i < hi && !((i - lo) & 1); });
  }
  if (isa<semantic::SVReplicationExpressionOp,
          semantic::SVReplicatedAssignmentPatternExpressionOp>(expr) &&
      ch.size() == 2) {
    LocalMask in = getLocalMask(ch[1]);
    return in.kind == K::Exact
               ? tryRebuild({copy(ch[0]), in.mask}, "this expression")
               : in;
  }
  if (isa<semantic::SVConversionExpressionOp>(expr) && ch.size() == 1) {
    LocalMask in = getLocalMask(ch.front());
    if (in.kind != K::Exact)
      return in;
    return getWidth(ch.front())
               ? tryRebuild({in.mask}, describeSource(ch.front()))
               : fallback(describeSource(ch.front()));
  }
  if (auto bin = dyn_cast<semantic::SVBinaryExpressionOp>(expr)) {
    using B = semantic::SVBinaryOperator;
    if (!llvm::is_contained({B::LogicalShiftLeft, B::LogicalShiftRight,
                             B::ArithmeticShiftLeft, B::ArithmeticShiftRight},
                            bin.getOperatorKind()) ||
        ch.size() != 2)
      return noZ();
    LocalMask lhs = getLocalMask(ch[0]);
    if (lhs.kind != K::Exact)
      return lhs;
    return isConstantOp(ch[1], symbols)
               ? tryRebuild({lhs.mask, copy(ch[1])}, "this expression")
               : fallback("this expression");
  }
  if (isa<semantic::SVEmptyArgumentExpressionOp>(expr))
    return placeholderResult.kind == K::Exact
               ? exact(copy(placeholderResult.mask))
               : placeholderResult;
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expr)) {
    if (call.getIsSystemCall() &&
        llvm::is_contained({"$signed", "$unsigned"}, call.getCalleeName()) &&
        ch.size() == 1) {
      LocalMask in = getLocalMask(ch.front());
      return in.kind == K::Exact ? tryRebuild({in.mask}, "this expression")
                                 : in;
    }
    return call.getIsSystemCall()
               ? opaque("this expression")
               : opaque("function '" + Twine(call.getCalleeName()) + "'");
  }
  if (auto path = getReferencedPath(expr)) {
    if (auto ref = expr->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
      if (auto sym = symbols.lookup(ref.getLeafReference().getValue());
          isa_and_nonnull<semantic::SVParameterSymbolOp,
                          semantic::SVEnumValueSymbolOp>(sym))
        return getLiteralZ(sym) ? spelled(*getLiteralZ(sym)) : noZ();
    return opaque("'" + Twine(*path) + "'");
  }
  return opaque(describeSource(expr));
}

HighZMaskResult HighZMasks::finalizeLocalMask(LocalMask local) {
  using K = LocalMask::Kind;
  if (local.kind == K::Exact) {
    if (purity.isPureExpression(local.mask,
                                [&](Operation *ref, Operation *decl, bool) {
                                  return canWaitForRead(ref, decl, descriptors);
                                }))
      return HighZMaskResult::exact(local.mask);
    return HighZMaskResult::unknown("this expression");
  }
  if (local.kind == K::NoZ)
    return HighZMaskResult::noZ();
  return (local.kind == K::Fallback || designHasZSource())
             ? HighZMaskResult::unknown(local.source)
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
  LocalMask saved = std::exchange(placeholderResult, LocalMask{});
  if (auto conn = dyn_cast<semantic::SVPortConnectionOp>(driver);
      conn && conn.getDirection() == semantic::SVArgumentDirection::Out) {
    if (Operation *in = getSingleRegionRoot(conn.getInternal()))
      placeholderResult = getLocalMask(in);
    else if (auto p = conn.getInternalPath())
      placeholderResult = isDeclaredTwoState(conn.getFormalType())
                              ? LocalMask{}
                              : LocalMask{LocalMask::Kind::Opaque, nullptr,
                                          ("'" + Twine(*p) + "'").str()};
  }
  LocalMask local = getLocalMask(value);
  placeholderResult = std::move(saved);
  return finalizeLocalMask(std::move(local));
}

HighZMaskResult HighZMasks::analyzeExpression(Operation *expression) {
  return expression ? finalizeLocalMask(getLocalMask(expression))
                    : HighZMaskResult::noZ();
}

void HighZMasks::attachMaskToValue(Operation *value, Operation *mask) {
  assert(value && mask && "attachMaskToValue requires value and exact mask");
  ++created;
  NamedAttrList attrs = copyLocationAttrs(value, getSemanticType(value));
  auto holder = semantic::SVHighZValueExpressionOp::create(
      builder, value->getLoc(), TypeRange{}, ValueRange{}, attrs.getAttrs());
  holder->moveBefore(value);
  Block &body = holder->getRegion(0).emplaceBlock();
  value->moveBefore(&body, body.end());
  mask->moveBefore(&body, body.end());
}

void HighZMasks::attachMask(Operation *driver, Operation *mask) {
  Operation *value = getDriverValue(driver);
  assert(value && mask && "attachMask requires driver value and exact mask");
  attachMaskToValue(value, mask);
}

} // namespace talos::simlowering
