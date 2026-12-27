//===- NativeWriterScope.h - Writers of separated planes --------*- C++ -*-===//
//
// The runtime's side of NativeRangeSync: the calls into generated code that
// may store into the generated planes, and the runtime's own stores into
// those planes alone.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_NATIVEWRITERSCOPE_H
#define TALOS_RUNTIME_LIB_NATIVEWRITERSCOPE_H

#include "NativeRangeSync.h"
#include "RuntimeInternal.h"

// The runtime wrote [bitOffset, bitOffset + bitWidth) of the generated
// planes without the canonical planes.
inline void markNativeRangeBitsUnlocked(talos_rt_context *context,
                                        uint64_t bitOffset, uint64_t bitWidth) {
  if (!context->stateValue.shared())
    if (NativeRangeSync *sync = context->nativeRangeSync.get())
      sync->markBits(bitOffset, bitWidth);
}
/// Sets nativeScheduleClockIngressPending if an Active ready bit is set. The
/// ready sets are the record of pending wakes; the flag is what the scheduler
/// asks for them (IEEE 1800-2023 4.5).
void deriveGeneratedIngress(talos_rt_context *context);
/// Compiled code has returned to the runtime. Its stores may have set ready
/// bits without the flag. The schedule's own code always can (`generated`), a
/// process body not if the compiler has certified the plan.
__attribute__((always_inline)) inline void
compiledCodeReturned(talos_rt_context *context, bool generated = false) {
  const auto *plan = context->nativeSchedulePlan;
  if (plan &&
      (generated ||
       !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_PRIVATE_READY_STORES)) &&
      !context->nativeScheduleClockIngressPending)
    deriveGeneratedIngress(context);
}
// Brackets a call into generated code that may store into the generated
// planes: an actor's entries, the NBA commit, or any other generated entry
// (open), the coordinator's included. The runtime may run while the call is
// in progress, as in a callback, and import then. While the planes are one
// image the writer is only counted, and without a range sync (no VPI
// application can run yet, or one first could while the generated schedule
// ran, until its next step) not even that: an import then copies everything.
// The context mutex is not required, as for the call.
enum class NativeWriter { Actor, NBACommit, Open };
class NativeWriterScope {
public:
  // Inline, only the switch: the counting runs out of line, so that it adds
  // nothing (no spills, no hoisted addresses) around the bracketed call.
  __attribute__((always_inline))
  NativeWriterScope(talos_rt_context *context, NativeWriter writer,
                    uint32_t actorSlot = UINT32_MAX, bool generated = false)
      : context(context),
        generated(generated || writer == NativeWriter::NBACommit),
        sync(context ? context->nativeRangeSync.get() : nullptr) {
    if (__builtin_expect(sync != nullptr, 0))
      tracked = enter(context, sync, writer, actorSlot);
  }
  NativeWriterScope(const NativeWriterScope &) = delete;
  NativeWriterScope &operator=(const NativeWriterScope &) = delete;
  __attribute__((always_inline)) ~NativeWriterScope() {
    if (__builtin_expect(sync != nullptr, 0))
      leave(context, sync, tracked);
    if (context)
      compiledCodeReturned(context, generated);
  }

private:
  // A generated image with store marks accounts for its writes even
  // across nested calls. Only VPI footprints require writer brackets.
  enum Tracking : uint8_t { Stores, Shared, Footprint };
  __attribute__((noinline)) static Tracking enter(talos_rt_context *context,
                                                  NativeRangeSync *sync,
                                                  NativeWriter writer,
                                                  uint32_t actorSlot) {
    if (sync->tracksStores())
      return Stores;
    if (context->stateValue.shared()) {
      sync->enterShared();
      return Shared;
    }
    sync->enter(writer == NativeWriter::Actor       ? sync->actor(actorSlot)
                : writer == NativeWriter::NBACommit ? sync->nbaCommit
                                                    : NativeRangeSync::whole);
    return Footprint;
  }
  __attribute__((noinline)) static void
  leave(talos_rt_context *context, NativeRangeSync *sync, Tracking tracked) {
    bool separated = !context->stateValue.shared();
    if (tracked == Footprint)
      sync->leave(separated);
    else if (tracked == Shared)
      sync->leaveShared(separated);
  }

  talos_rt_context *context;
  const bool generated;
  NativeRangeSync *sync;
  // Set and read only with sync.
  Tracking tracked;
};

#endif
