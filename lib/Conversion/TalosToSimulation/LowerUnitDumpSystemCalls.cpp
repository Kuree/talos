//===- LowerUnitDumpSystemCalls.cpp - Lower waveform dump tasks ---------===//
//
// `$dumpvars` and friends configure a runtime facility rather than observing
// values themselves: collection is a once-per-time-slot difference over the
// canonical state planes. These lowerings therefore carry only the selection,
// never a per-variable site.
//
//===----------------------------------------------------------------------===//

#include "LowerUnit.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "llvm/ADT/StringSet.h"

using namespace mlir;

namespace talos::simlowering {

FailureOr<Value>
UnitLowering::lowerDumpSystemCall(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  StringRef name = op.getCalleeName();
  Value context = function.getBody().front().getArgument(0);
  auto i32 = builder.getI32Type();
  auto i64 = builder.getI64Type();

  auto constant = [&](IntegerType type, int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(type, value));
  };
  auto dummyTaskResult = [&]() -> Value {
    return constant(builder.getI1Type(), 0);
  };
  auto stringLiteral = [&](Operation *child) {
    Operation *spelling = child;
    while (isa<semantic::SVConversionExpressionOp>(spelling)) {
      SmallVector<Operation *> convertedChildren = getChildren(spelling);
      if (convertedChildren.size() != 1)
        break;
      spelling = convertedChildren.front();
    }
    return dyn_cast<semantic::SVStringLiteralOp>(spelling);
  };
  auto bytesConstant = [&](Location where, StringRef text) -> Value {
    return sim::SimBytesConstantOp::create(builder, where, text).getResult();
  };
  auto timescaleExponent = [&]() -> Value {
    int32_t exponent = -9;
    if (auto design = function->getParentOfType<sim::SimDesignOp>())
      if (IntegerAttr precisionFs = design.getTimePrecisionFsAttr()) {
        exponent = -15;
        for (uint64_t scale = precisionFs.getValue().getZExtValue(); scale > 1;
             scale /= 10)
          ++exponent;
      }
    return constant(i32, exponent);
  };

  // IEEE 1800-2023 Annex D tasks acting on the tool reach the runtime through
  // its host command entry, as a command no SystemVerilog string can spell since
  // it starts with a NUL (6.16). See runtime/lib/System.cpp.
  Type stringType = sim::StringType::get(function.getContext());
  auto stringConstant = [&](StringRef text) -> Value {
    return sim::SimStringLiteralOp::create(builder, location, stringType, text);
  };
  auto controlCall = [&](StringRef task, ArrayRef<Value> arguments) -> Value {
    std::string head(1, '\0');
    head += task.str();
    SmallVector<Value> parts{stringConstant(head)};
    for (Value argument : arguments) {
      parts.push_back(stringConstant(StringRef("\0", 1)));
      parts.push_back(argument);
    }
    Value command = parts.size() == 1
                        ? parts.front()
                        : Value(sim::SimStringConcatOp::create(
                              builder, location, stringType, parts));
    return sim::SimSystemOp::create(builder, location, i32, context, command)
        .getResult();
  };
  auto stringArgument = [&](Operation *child) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    return convert(*value, stringType, isSignedNode(child), location);
  };
  auto integerArgument = [&](Operation *child) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(child);
    FailureOr<Value> integer =
        succeeded(value) ? convert(*value, i64, true, location)
                         : FailureOr<Value>(failure());
    if (failed(integer))
      return failure();
    return Value(sim::SimStringFormatIntegerOp::create(
        builder, location, stringType, *integer, sim::Radix::Decimal, true));
  };
  // The referenced scope or variable; a select stands for its whole vector
  // (D.13).
  auto rootPath = [](Operation *child) -> StringAttr {
    while (child) {
      if (auto path = child->getAttrOfType<StringAttr>("referenced_path"))
        return path;
      SmallVector<Operation *> nested = getChildren(child);
      child = nested.empty() ? nullptr : nested.front();
    }
    return {};
  };
  if (name == "$log" || name == "$input") {
    SmallVector<Value, 1> arguments;
    if (!children.empty()) {
      FailureOr<Value> path = stringArgument(children.front());
      if (failed(path))
        return failure();
      arguments.push_back(*path);
    }
    controlCall(name.drop_front(), arguments);
    return dummyTaskResult();
  }
  if (name == "$nolog") {
    controlCall("nolog", {});
    return dummyTaskResult();
  }
  if (name == "$reset") {
    // The reset_value and whether the stop_value enters interactive mode
    // cross the reset (D.8, with an omitted argument 0); see the runtime.
    SmallVector<Value, 2> arguments;
    for (size_t index : {size_t(1), size_t(0)}) {
      if (children.size() <= index) {
        arguments.push_back(stringConstant("0"));
        continue;
      }
      FailureOr<Value> value = integerArgument(children[index]);
      if (failed(value))
        return failure();
      arguments.push_back(*value);
    }
    controlCall("reset", arguments);
    return dummyTaskResult();
  }
  if (name == "$reset_count" || name == "$reset_value") {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    return convert(controlCall(name.drop_front(), {}), *type, true, location);
  }
  if (name == "$showscopes") {
    SmallVector<Value> arguments;
    if (!children.empty()) {
      FailureOr<Value> level = integerArgument(children.front());
      if (failed(level))
        return failure();
      arguments.push_back(*level);
    } else {
      arguments.push_back(stringConstant("0"));
    }
    if (auto entries = op->getAttrOfType<ArrayAttr>("list_source"))
      for (auto entry : entries.getAsRange<StringAttr>())
        arguments.push_back(stringConstant(entry.getValue()));
    controlCall("showscopes", arguments);
    return dummyTaskResult();
  }
  // $showvars reads the design database, which a dump operation retains; flushing
  // a dump that does not exist does nothing else.
  if (name == "$scope" || name == "$showvars") {
    sim::SimDumpFlushOp::create(builder, location, context);
    SmallVector<Value> arguments;
    {
      for (Operation *child : children) {
        StringAttr path = rootPath(child);
        if (!path) {
          emitError(location) << name << " requires a hierarchical name";
          return failure();
        }
        arguments.push_back(stringConstant(path.getValue()));
      }
    }
    controlCall(name.drop_front(), arguments);
    return dummyTaskResult();
  }
  if (name == "$list") {
    SmallVector<Value> arguments;
    if (auto entries = op->getAttrOfType<ArrayAttr>("list_source"))
      for (auto entry : entries.getAsRange<StringAttr>())
        arguments.push_back(stringConstant(entry.getValue()));
    controlCall("list", arguments);
    return dummyTaskResult();
  }

  // The header carries the elaborated design precision as a decimal exponent
  // in seconds; the runtime cannot recover it from the state image.
  auto declareTimescale = [&]() {
    auto design = function->getParentOfType<sim::SimDesignOp>();
    if (!design)
      return;
    IntegerAttr precisionFs = design.getTimePrecisionFsAttr();
    if (!precisionFs)
      return;
    int32_t exponent = -15;
    for (uint64_t scale = precisionFs.getValue().getZExtValue(); scale > 1;
         scale /= 10)
      ++exponent;
    sim::SimDumpTimescaleOp::create(builder, location, context,
                                    constant(i32, exponent));
  };

  auto lowerDumpPortsPath = [&](Operation *child,
                                bool defaultPath) -> FailureOr<Value> {
    Type stringType = sim::StringType::get(function.getContext());
    if (!child)
      return sim::SimStringLiteralOp::create(
                 builder, location, stringType,
                 builder.getStringAttr(defaultPath ? "dumpports.vcd" : ""))
          .getResult();
    FailureOr<Value> value = failure();
    if (auto arbitrary =
            dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(child))
      value = lowerReferencedValue(child, arbitrary.getReferencedPath(), false);
    else
      value = lowerExpression(child);
    if (failed(value))
      return failure();
    return convert(*value, stringType, isSignedNode(child),
                   getSemanticLocation(child));
  };

  if (name == "$dumpports") {
    // Slang deliberately accepts the common compatibility extension of zero
    // or more module selections followed by one optional filename, including
    // a filename-only call. Preserve that already-validated AST contract;
    // the strict LRM forms are a subset, including `(, filename)`.
    Operation *pathChild = nullptr;
    SmallVector<Operation *> scopes(children.begin(), children.end());
    if (!scopes.empty()) {
      Operation *last = scopes.back();
      if (auto arbitrary =
              dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(last)) {
        StringRef path = arbitrary.getReferencedPath();
        if (values.lookup(path) || lvalues.lookup(path)) {
          pathChild = last;
          scopes.pop_back();
        }
      } else if (!isa<semantic::SVEmptyArgumentExpressionOp>(last)) {
        pathChild = last;
        scopes.pop_back();
      }
    }
    if (!scopes.empty() &&
        isa<semantic::SVEmptyArgumentExpressionOp>(scopes.front()))
      scopes.erase(scopes.begin());
    if (llvm::any_of(scopes, [](Operation *scope) {
          return isa<semantic::SVEmptyArgumentExpressionOp>(scope) ||
                 !isa<semantic::SVArbitrarySymbolExpressionOp>(scope) ||
                 !scope->hasAttr("referenced_path");
        })) {
      emitError(location)
          << "$dumpports requires module-instance selections followed by an "
             "optional file name";
      return failure();
    }
    for (Operation *scope : scopes) {
      if (!sim::has<sim::metadata::DumpportsScope>(scope)) {
        emitError(getSemanticLocation(scope))
            << "$dumpports selection must name a module instance";
        return failure();
      }
    }
    FailureOr<Value> path = lowerDumpPortsPath(pathChild, true);
    if (failed(path))
      return failure();
    SmallVector<StringRef> scopePaths;
    if (scopes.empty()) {
      auto current = op->getAttrOfType<StringAttr>("system_scope_path");
      if (!current || current.getValue().empty()) {
        emitError(location)
            << "$dumpports has no calling module for its default selection";
        return failure();
      }
      scopePaths.push_back(current.getValue());
    } else {
      // IEEE 1800-2023 21.7.3.1 (lrm-2023.txt:45765): each scope in the
      // scope_list shall be unique; Talos reads the rule as an error. The
      // elaborated path names the instance. The runtime checks the scopes
      // against the earlier calls (lrm-2023.txt:45765-45766).
      llvm::StringSet<> seen;
      for (Operation *scope : scopes) {
        StringRef scopePath =
            scope->getAttrOfType<StringAttr>("referenced_path").getValue();
        if (!seen.insert(scopePath).second) {
          emitError(getSemanticLocation(scope))
              << "$dumpports selects " << scopePath
              << " more than once; each scope shall be unique";
          return failure();
        }
        scopePaths.push_back(scopePath);
      }
    }
    // One op is the whole call: the runtime checks the file and its scopes
    // against the earlier calls.
    Type stringType = sim::StringType::get(function.getContext());
    SmallVector<Value> scopeValues;
    for (StringRef scope : scopePaths)
      scopeValues.push_back(sim::SimStringLiteralOp::create(
          builder, location, stringType, builder.getStringAttr(scope)));
    Value exponent = timescaleExponent();
    sim::SimDumpPortsOp::create(builder, location, context, *path, exponent,
                                scopeValues);
    return dummyTaskResult();
  }

  if (name == "$dumpportsoff" || name == "$dumpportson" ||
      name == "$dumpportsall" || name == "$dumpportsflush") {
    if (children.size() > 1) {
      emitError(location) << name << " accepts at most one file name";
      return failure();
    }
    FailureOr<Value> path = lowerDumpPortsPath(
        children.empty() ? nullptr : children.front(), false);
    if (failed(path))
      return failure();
    sim::DumpPortsAction action =
        name == "$dumpportsoff"   ? sim::DumpPortsAction::Off
        : name == "$dumpportson"  ? sim::DumpPortsAction::On
        : name == "$dumpportsall" ? sim::DumpPortsAction::All
                                  : sim::DumpPortsAction::Flush;
    sim::SimDumpPortsControlOp::create(builder, location, context, *path,
                                       action, constant(i64, 0));
    return dummyTaskResult();
  }

  if (name == "$dumpportslimit") {
    if (children.empty() || children.size() > 2) {
      emitError(location)
          << "$dumpportslimit requires a byte count and optional file name";
      return failure();
    }
    FailureOr<Value> bytes = lowerExpression(children.front());
    if (failed(bytes))
      return failure();
    FailureOr<Value> limit =
        convert(*bytes, i64, isSignedNode(children.front()), location);
    FailureOr<Value> path = lowerDumpPortsPath(
        children.size() == 2 ? children.back() : nullptr, false);
    if (failed(limit) || failed(path))
      return failure();
    sim::SimDumpPortsControlOp::create(builder, location, context, *path,
                                       sim::DumpPortsAction::Limit, *limit);
    return dummyTaskResult();
  }

  if (name == "$dumpfile") {
    if (children.size() > 1) {
      emitError(location) << "$dumpfile accepts at most one file name";
      return failure();
    }
    declareTimescale();
    if (children.empty()) {
      sim::SimDumpOpenOp::create(builder, location, context,
                                 bytesConstant(location, "dump.vcd"));
      return dummyTaskResult();
    }
    if (auto literal = stringLiteral(children.front())) {
      sim::SimDumpOpenOp::create(builder, location, context,
                                 bytesConstant(getSemanticLocation(literal),
                                               literal.getConstantValue()));
      return dummyTaskResult();
    }
    FailureOr<Value> pathValue = lowerExpression(children.front());
    if (failed(pathValue))
      return failure();
    Type stringType = sim::StringType::get(function.getContext());
    FailureOr<Value> path = convert(*pathValue, stringType,
                                    isSignedNode(children.front()), location);
    if (failed(path))
      return failure();
    sim::SimDumpOpenStringOp::create(builder, location, context, *path);
    return dummyTaskResult();
  }

  if (name == "$dumpvars") {
    declareTimescale();
    if (children.empty()) {
      // `$dumpvars` with no arguments selects the whole design.
      sim::SimDumpVarsOp::create(builder, location, context, constant(i64, 0),
                                 bytesConstant(location, ""));
      return dummyTaskResult();
    }
    // The first argument is a constant depth; the rest are hierarchical
    // references, which elaboration has already resolved to full paths.
    FailureOr<Value> levels = lowerExpression(children.front());
    if (failed(levels))
      return failure();
    FailureOr<Value> depth =
        convert(*levels, i64, isSignedNode(children.front()), location);
    if (failed(depth))
      return failure();
    if (children.size() == 1) {
      sim::SimDumpVarsOp::create(builder, location, context, *depth,
                                 bytesConstant(location, ""));
      return dummyTaskResult();
    }
    for (Operation *child : llvm::drop_begin(children)) {
      auto path = child->getAttrOfType<StringAttr>("referenced_path");
      if (!path) {
        emitError(getSemanticLocation(child))
            << "$dumpvars requires a hierarchical scope or variable reference";
        return failure();
      }
      sim::SimDumpVarsOp::create(
          builder, location, context, *depth,
          bytesConstant(getSemanticLocation(child), path.getValue()));
    }
    return dummyTaskResult();
  }

  if (name == "$dumpoff" || name == "$dumpon") {
    if (!children.empty()) {
      emitError(location) << name << " accepts no arguments";
      return failure();
    }
    sim::SimDumpControlOp::create(builder, location, context,
                                  name == "$dumpon");
    return dummyTaskResult();
  }

  if (name == "$dumpall") {
    if (!children.empty()) {
      emitError(location) << "$dumpall accepts no arguments";
      return failure();
    }
    sim::SimDumpAllOp::create(builder, location, context);
    return dummyTaskResult();
  }

  if (name == "$dumpflush") {
    if (!children.empty()) {
      emitError(location) << "$dumpflush accepts no arguments";
      return failure();
    }
    sim::SimDumpFlushOp::create(builder, location, context);
    return dummyTaskResult();
  }

  if (name == "$dumplimit") {
    if (children.size() != 1) {
      emitError(location) << "$dumplimit requires one byte count";
      return failure();
    }
    FailureOr<Value> bytes = lowerExpression(children.front());
    if (failed(bytes))
      return failure();
    FailureOr<Value> limit =
        convert(*bytes, i64, isSignedNode(children.front()), location);
    if (failed(limit))
      return failure();
    sim::SimDumpLimitOp::create(builder, location, context, *limit);
    return dummyTaskResult();
  }

  emitError(location) << "unsupported waveform system call " << name;
  return failure();
}

} // namespace talos::simlowering
