//===- SimulationEvalNBAQueue.h - Generated ordered NBA storage -*- C++ -*-===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_EVAL_NBA_QUEUE_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_EVAL_NBA_QUEUE_H

#include "SimulationToLLVMCoroutinePrivate.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "talos/Runtime/EvalNBAQueue.h"
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace talos::detail {

inline constexpr llvm::StringLiteral evalNBAQueueName =
    "__talos_eval_ordered_nba_queue_v1";

// Use the target's struct layout, not host pointer offsets. These fields match
// runtime::EvalNBAQueue; its records contain four consecutive i64 fields.
inline mlir::Value evalNBAQueueField(mlir::OpBuilder &builder,
                                     mlir::Location loc, unsigned field) {
  auto pointer = mlir::LLVM::LLVMPointerType::get(builder.getContext());
  auto type = mlir::LLVM::LLVMStructType::getLiteral(
      builder.getContext(), {pointer, builder.getI32Type(),
                             builder.getI32Type(), builder.getI32Type()});
  auto base =
      mlir::LLVM::AddressOfOp::create(builder, loc, pointer, evalNBAQueueName);
  return mlir::LLVM::GEPOp::create(
      builder, loc, pointer, type, base,
      llvm::ArrayRef<mlir::LLVM::GEPArg>{0, static_cast<int32_t>(field)});
}

// The queue data pointer is stable across a drain or a reserved append.
// EvalNBARecord contains only i64 words, even on a two-state route.
class EvalNBARecords {
  using Record = runtime::EvalNBARecord;

public:
  EvalNBARecords(mlir::OpBuilder &builder, mlir::Location loc)
      : builder(builder), loc(loc),
        data(mlir::LLVM::LoadOp::create(
            builder, loc,
            mlir::LLVM::LLVMPointerType::get(builder.getContext()),
            evalNBAQueueField(builder, loc, 0))) {}

  mlir::Value at(mlir::Value index) const {
    constexpr unsigned words = sizeof(Record) / sizeof(uint64_t);
    auto type = mlir::LLVM::LLVMArrayType::get(builder.getI64Type(), words);
    return mlir::LLVM::GEPOp::create(builder, loc, data.getType(), type, data,
                                     mlir::ValueRange{index});
  }

  void storeWord(mlir::Value record, uint64_t word, mlir::Value value) const {
    mlir::LLVM::StoreOp::create(
        builder, loc, value,
        byteGEP(builder, loc, record, word * sizeof(uint64_t)),
        sizeof(uint64_t));
  }

  mlir::Value loadSite(mlir::Value record) const {
    return load(record, offsetof(Record, site));
  }
  mlir::Value loadOffset(mlir::Value record) const {
    return load(record, offsetof(Record, offset));
  }
  mlir::Value loadValue(mlir::Value record) const {
    return load(record, offsetof(Record, value));
  }
  mlir::Value loadUnknown(mlir::Value record) const {
    return load(record, offsetof(Record, unknown));
  }

private:
  mlir::Value load(mlir::Value record, uint64_t offset) const {
    return mlir::LLVM::LoadOp::create(builder, loc, builder.getI64Type(),
                                      byteGEP(builder, loc, record, offset),
                                      sizeof(uint64_t));
  }

  mlir::OpBuilder &builder;
  mlir::Location loc;
  mlir::Value data;
};

// A payload wider than one record is staged as consecutive records of at most
// 64 bits. Each chunk drains through its own switch case and so needs a site
// identity of its own. Source NBA site IDs are dense and far below 2^48; the
// top bit keeps chunk identities disjoint from them.
inline constexpr uint64_t evalNBAChunkTag = uint64_t{1} << 63;
inline constexpr unsigned evalNBAChunkShift = 48;
inline constexpr uint64_t evalNBASourceMask =
    (uint64_t{1} << evalNBAChunkShift) - 1;
inline constexpr uint64_t evalNBAChunkMask =
    ~(evalNBAChunkTag | evalNBASourceMask);
inline constexpr uint64_t evalNBAChunkIndexMask =
    evalNBAChunkMask >> evalNBAChunkShift;
inline constexpr uint64_t evalNBAChunkIndex(uint64_t site) {
  return (site >> evalNBAChunkShift) & evalNBAChunkIndexMask;
}
inline uint64_t evalNBAChunkSite(uint64_t site, uint64_t chunk) {
  assert(site <= evalNBASourceMask && chunk <= evalNBAChunkIndexMask &&
         "NBA site or chunk index exceeds the chunk-site encoding");
  return evalNBAChunkTag | (chunk << evalNBAChunkShift) | site;
}

inline mlir::Value evalNBAQueueSize(mlir::OpBuilder &builder,
                                    mlir::Location loc) {
  return mlir::LLVM::LoadOp::create(builder, loc, builder.getI32Type(),
                                    evalNBAQueueField(builder, loc, 1), 4);
}

} // namespace talos::detail

#endif
