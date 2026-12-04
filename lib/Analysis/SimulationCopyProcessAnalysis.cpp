//===- SimulationCopyProcessAnalysis.cpp - Copy admission ----------------===//

#include "talos/Analysis/SimulationCopyProcessAnalysis.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

using namespace mlir;

namespace talos::analysis {

static sim::SimSuspendChangeOp getCopyProcessWait(sim::SimFuncOp function) {
  if (function.isExternal() ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      (function.getEntryKind() != sim::EntryKind::PortInput &&
       function.getEntryKind() != sim::EntryKind::PortOutput &&
       function.getEntryKind() != sim::EntryKind::Continuous) ||
      function.getBody().getBlocks().size() != 2)
    return {};
  Block &entry = function.getBody().front();
  Block &body = function.getBody().back();
  auto branch = dyn_cast<cf::BranchOp>(entry.getTerminator());
  if (!llvm::hasSingleElement(entry) || !branch || branch.getDest() != &body ||
      body.getNumArguments() != 0)
    return {};
  auto wait = dyn_cast<sim::SimSuspendChangeOp>(body.getTerminator());
  if (!wait || wait.getContinuation() != &body ||
      !wait.getContinuationOperands().empty())
    return {};

  return wait;
}

std::optional<CaptureCopyProcess>
getCaptureCopyProcess(sim::SimFuncOp function) {
  auto wait = getCopyProcessWait(function);
  if (!wait)
    return std::nullopt;
  Block &entry = function.getBody().front();
  Block &body = *wait->getBlock();
  Value source, destination;
  if (body.getOperations().size() == 3) {
    auto load = dyn_cast<sim::SimRefLoadOp>(body.front());
    auto store = dyn_cast<sim::SimRefStoreOp>(*std::next(body.begin()));
    if (!load || !store || store.getValue() != load.getResult())
      return std::nullopt;
    source = load.getReference();
    destination = store.getReference();
  } else if (body.getOperations().size() == 2) {
    auto copy = dyn_cast<sim::SimRefCopyOp>(body.front());
    if (!copy)
      return std::nullopt;
    source = copy.getSource();
    destination = copy.getDestination();
  } else {
    return std::nullopt;
  }
  if (source != wait.getWatched() || source.getType() != destination.getType())
    return std::nullopt;
  // IEEE 1800-2023 7.2.1/7.4.1: whole packed structures/arrays are single
  // vectors. Equal reference types preserve their exact width, state domain
  // and bit ordering; no unpacked layout or assignment conversion is inferred.
  auto reference = dyn_cast<sim::RefType>(source.getType());
  if (!reference || !sim::getPackedWidth(reference.getElementType()))
    return std::nullopt;
  auto storageCapture = [&](Value value) {
    auto argument = dyn_cast<BlockArgument>(value);
    if (!argument || argument.getOwner() != &entry)
      return false;
    auto kind = function.getArgAttrOfType<IntegerAttr>(
        argument.getArgNumber(), sim::metadata::CaptureKind::getNameStr());
    return kind &&
           kind.getInt() == static_cast<int32_t>(sim::CaptureKind::Storage);
  };
  // IEEE 1800-2023 4.4.2.2, 4.9.1/4.9.6 and 9.4.2: retain Active execution,
  // the first evaluation and every source
  // change activation, including the original store's publication behavior.
  // This is an execution-shape proof, never permission to merge storage.
  if (!storageCapture(source) || !storageCapture(destination))
    return std::nullopt;
  return CaptureCopyProcess{cast<BlockArgument>(source).getArgNumber(),
                            cast<BlockArgument>(destination).getArgNumber()};
}

bool isCaptureCopyProcess(sim::SimFuncOp function) {
  return getCaptureCopyProcess(function).has_value();
}

// Capture specialization can replace a function argument with a fixed lookup.
static SmallVector<Operation *, 4> copyOperations(Block &block,
                                                  bool skipLookups) {
  SmallVector<Operation *, 4> ops;
  for (Operation &op : block)
    if (!skipLookups || !isa<sim::SimContextStorageOp, sim::SimContextNetOp,
                             sim::SimContextDriverOp>(op))
      ops.push_back(&op);
  return ops;
}

template <typename Write>
static Write getConstantPortWrite(sim::SimFuncOp function, bool skipLookups) {
  if (function.isExternal() || !llvm::hasSingleElement(function.getBody()) ||
      function.getEntryKind() != sim::EntryKind::PortInitialize)
    return {};
  auto ops = copyOperations(function.getBody().front(), skipLookups);
  if (ops.size() != 3 || !ops.front()->hasTrait<OpTrait::ConstantLike>() ||
      !isa<sim::SimReturnOp>(ops.back()))
    return {};
  auto write = dyn_cast<Write>(ops[1]);
  return write && write.getValue().getDefiningOp() == ops.front() ? write
                                                                  : Write{};
}

bool isConstantPortInitializer(sim::SimFuncOp function) {
  return static_cast<bool>(getConstantPortWrite<sim::SimRefStoreOp>(
      function, /*skipLookups=*/false));
}

sim::SimDriverDriveOp getNetCopyDrive(sim::SimFuncOp function) {
  if (function.getHomeRegion() != sim::EventRegion::Active)
    return {};
  if (function.getEntryKind() == sim::EntryKind::PortInitialize)
    return getConstantPortWrite<sim::SimDriverDriveOp>(function,
                                                       /*skipLookups=*/true);
  auto wait = getCopyProcessWait(function);
  if (!wait)
    return {};
  auto ops = copyOperations(*wait->getBlock(), /*skipLookups=*/true);
  if (ops.size() < 3)
    return {};
  auto drive = dyn_cast<sim::SimDriverDriveOp>(ops[ops.size() - 2]);
  if (!drive)
    return {};
  Value value = drive.getValue();
  // Packed views and two-to-four-state promotion preserve the loaded bits.
  for (Operation *conversion :
       llvm::reverse(ArrayRef(ops).drop_front().drop_back(2))) {
    if (!isa<sim::SimLogicFromBitsOp, sim::SimPackedFlattenOp,
             sim::SimPackedUnflattenOp>(conversion) ||
        conversion->getResult(0) != value)
      return {};
    value = conversion->getOperand(0);
  }
  if (auto load = dyn_cast<sim::SimRefLoadOp>(ops.front()))
    return load.getReference() == wait.getWatched() && load.getResult() == value
               ? drive
               : sim::SimDriverDriveOp{};
  if (auto read = dyn_cast<sim::SimNetReadOp>(ops.front()))
    if (read.getNet() == wait.getWatched() && read.getResult() == value)
      return drive;
  return {};
}

} // namespace talos::analysis
