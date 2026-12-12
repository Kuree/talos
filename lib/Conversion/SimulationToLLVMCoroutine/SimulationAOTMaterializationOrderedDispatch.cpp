//===- SimulationAOTMaterializationOrderedDispatch.cpp - Record dispatch --===//
//
// The ordered NBA queue drain's dispatch: each record, in staging order,
// branches to the commit case of its site.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "SimulationEvalNBAQueue.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"

using namespace mlir;

namespace talos::detail {

void NativeEvalPlanBuilder::emitOrderedNBADispatch(
    Value site, ArrayRef<std::pair<uint64_t, Block *>> cases, Block *invalid) {
  auto block = [&]() {
    auto *result = new Block;
    nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                           result);
    return result;
  };
  auto dispatch = [&](Value key, Block *otherwise,
                      ArrayRef<std::pair<uint64_t, Block *>> keyed) {
    SmallVector<APInt> values;
    SmallVector<Block *> destinations;
    SmallVector<ValueRange> operands;
    for (auto [value, destination] : keyed) {
      values.emplace_back(64, value);
      destinations.push_back(destination);
      operands.push_back(ValueRange{});
    }
    return LLVM::SwitchOp::create(builder, location, key, otherwise,
                                  ValueRange{}, values, destinations, operands);
  };

  // A chunk site holds its source site below bit 48 and its chunk number
  // below the top bit (evalNBAChunkSite). Each such key is an isolated 64-bit
  // value, so one switch over them lowers to a search tree whose compare
  // constants code generation hoists out of the drain loop, all live across
  // every case. Chunk records therefore branch on their source site and then
  // on their chunk number: both keys are small, and adjacent chunks of one
  // source that share a commit become one range. Every other site keeps its
  // exact 64-bit key in the first switch, and every record no case names
  // still reaches `invalid`.
  SmallVector<std::pair<uint64_t, Block *>> sites;
  llvm::MapVector<uint64_t, SmallVector<std::pair<uint64_t, Block *>>> chunks;
  for (auto [key, destination] : cases)
    if (key & evalNBAChunkTag)
      chunks[key & evalNBASourceMask].push_back(
          {evalNBAChunkIndex(key), destination});
    else
      sites.push_back({key, destination});
  Block *chunked = chunks.empty() ? invalid : block();
  // Each iteration of the drain starts here. Its cases address hundreds of
  // state words at constant offsets; bases derived again at this point keep
  // those addresses inside the iteration instead of live across the loop.
  native::mark<native::StateBasesPerIteration>(dispatch(site, chunked, sites));
  if (chunks.empty())
    return;

  builder.setInsertionPointToStart(chunked);
  Block *bySource = block();
  // Each operand is named so that every host compiler emits the operations
  // in the same order.
  Value zero = llvmConstant(builder, location, i64, 0);
  Value isChunk = arith::CmpIOp::create(builder, location,
                                        arith::CmpIPredicate::slt, site, zero);
  cf::CondBranchOp::create(builder, location, isChunk, bySource, ValueRange{},
                           invalid, ValueRange{});
  builder.setInsertionPointToStart(bySource);
  Value sourceBits = llvmConstant(builder, location, i64, evalNBASourceMask);
  Value source = arith::AndIOp::create(builder, location, site, sourceBits);
  Value chunkShift = llvmConstant(builder, location, i64, evalNBAChunkShift);
  Value shifted = arith::ShRUIOp::create(builder, location, site, chunkShift);
  Value chunkBits = llvmConstant(builder, location, i64, evalNBAChunkIndexMask);
  Value chunk = arith::AndIOp::create(builder, location, shifted, chunkBits);
  SmallVector<std::pair<uint64_t, Block *>> sources;
  for (auto &entry : chunks)
    sources.push_back({entry.first, block()});
  dispatch(source, invalid, sources);
  for (auto [entry, target] : llvm::zip_equal(chunks, sources)) {
    builder.setInsertionPointToStart(target.second);
    dispatch(chunk, invalid, entry.second);
  }
}

} // namespace talos::detail
