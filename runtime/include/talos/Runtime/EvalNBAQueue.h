//===- EvalNBAQueue.h - Ordered generated NBA staging ------------*- C++
//-*-===//

#ifndef TALOS_RUNTIME_EVALNBAQUEUE_H
#define TALOS_RUNTIME_EVALNBAQUEUE_H

#include "talos/Runtime/Runtime.h"
#include <cstdint>

namespace talos::runtime {

// Generated code appends and drains these POD records directly. Only capacity
// growth crosses an allocator boundary; no actor or scheduler work happens
// there. Keeping every record preserves repeated writes and intermediate edges.
struct EvalNBARecord {
  uint64_t site;
  uint64_t offset;
  uint64_t value;
  uint64_t unknown;
};
static_assert(sizeof(EvalNBARecord) == 4 * sizeof(uint64_t));

// A packed wide assignment has one site and destination offset, followed
// by all of its value words and then all of its unknown words. The FIFO
// size and capacity remain in EvalNBARecord units. Legacy chunk sites use
// the top bit and ordinary semantic sites fit in the bottom 48 bits.
inline constexpr uint64_t packedWideNBATag = uint64_t{1} << 62;
inline constexpr bool isPackedWideNBASite(uint64_t site) {
  return (site >> 48) == (packedWideNBATag >> 48);
}
inline constexpr uint64_t packedWideNBARecords(uint64_t words) {
  return (words + 2) / 2;
}

// An assignment of more than 64 bits is captured in records of at most 64
// bits. Each one has a site of its own, whose top bit keeps it apart from the
// sites of the source, which are dense and far below 2^48. Those of one
// execution follow each other in ascending order. A record that changes
// nothing can be left out.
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

// What a record of `site` assigns to: `width` bits of an NBA root.
struct EvalNBASite {
  uint64_t site;
  uint64_t width;
  uint32_t root;
  uint32_t reserved;
};
static_assert(sizeof(EvalNBASite) == 3 * sizeof(uint64_t));

struct EvalNBAQueue {
  EvalNBARecord *data = nullptr;
  uint32_t size = 0;
  uint32_t capacity = 0;
  uint32_t error = TALOS_RT_OK;
};

} // namespace talos::runtime

extern "C" talos_rt_status
talos_rt_v1_eval_nba_reserve(talos_rt_context *context,
                             talos::runtime::EvalNBAQueue *queue);
extern "C" talos_rt_status
talos_rt_v1_eval_nba_reserve_records(talos_rt_context *context,
                                     talos::runtime::EvalNBAQueue *queue,
                                     uint32_t records);

// Append the captured planes as one FIFO record. The caller publishes
// readiness only after this append succeeds.
extern "C" talos_rt_status talos_rt_v1_eval_nba_capture_word(
    talos_rt_context *context, talos::runtime::EvalNBAQueue *queue,
    uint64_t site, uint64_t offset, uint64_t value, uint64_t unknown);

// IEEE 1800-2023 4.6(b), 10.4.2: when the runtime runs a time step without the
// generated schedule, it also performs the assignments that generated code has
// captured. This empties `queue` into the queue of the runtime, in order and
// before what that executes from then on. `sites` lists the sites of the
// records in ascending order.
extern "C" talos_rt_status talos_rt_v1_eval_nba_hand_over(
    talos_rt_context *context, talos::runtime::EvalNBAQueue *queue,
    const talos::runtime::EvalNBASite *sites, uint64_t count);

#endif
