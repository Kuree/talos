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
// Brackets a call into generated code that may store into the generated
// planes: an actor's entries, the NBA commit, or any other generated entry
// (open), the coordinator's included. The runtime may run while the call is
// in progress, as in a callback, and import then. While the planes are one
// image the writer is only counted, and while no VPI application can run
// (nativeRangeSync is null) not even that: the planes stay one image
// until an application's VPI call separates them. The context mutex is not
// required, as for the call.
enum class NativeWriter { Actor, NBACommit, Open };
class NativeWriterScope {
public:
  // Inline, only the switch: the counting runs out of line, so that it adds
  // nothing (no spills, no hoisted addresses) around the bracketed call.
  __attribute__((always_inline))
  NativeWriterScope(talos_rt_context *context, NativeWriter writer,
                    uint32_t actorSlot = UINT32_MAX)
      : context(context),
        sync(context ? context->nativeRangeSync.get() : nullptr) {
    if (__builtin_expect(sync != nullptr, 0))
      tracked = enter(context, sync, writer, actorSlot);
  }
  NativeWriterScope(const NativeWriterScope &) = delete;
  NativeWriterScope &operator=(const NativeWriterScope &) = delete;
  __attribute__((always_inline)) ~NativeWriterScope() {
    if (__builtin_expect(sync != nullptr, 0))
      leave(context, sync, tracked);
  }

private:
  // Returns whether the writer is tracked: the planes are apart.
  __attribute__((noinline)) static bool enter(talos_rt_context *context,
                                              NativeRangeSync *sync,
                                              NativeWriter writer,
                                              uint32_t actorSlot) {
    if (context->stateValue.shared()) {
      sync->enterShared();
      return false;
    }
    sync->enter(writer == NativeWriter::Actor       ? sync->actor(actorSlot)
                : writer == NativeWriter::NBACommit ? sync->nbaCommit
                                                    : NativeRangeSync::whole);
    return true;
  }
  __attribute__((noinline)) static void
  leave(talos_rt_context *context, NativeRangeSync *sync, bool tracked) {
    bool separated = !context->stateValue.shared();
    if (tracked)
      sync->leave(separated);
    else
      sync->leaveShared(separated);
  }

  talos_rt_context *context;
  NativeRangeSync *sync;
  // Set and read only with sync.
  bool tracked;
};

// Brackets a scheduler run: the running writers, the generated code that
// reached the run through a runtime entry, are suspended until it returns.
// While the planes are one image the run suspends nothing: a writer then is
// only counted, and if the planes come apart during the run its footprint is
// open until it ends.
class NativeWritersSuspended {
public:
  explicit NativeWritersSuspended(talos_rt_context *context)
      : sync(context && !context->stateValue.shared()
                 ? context->nativeRangeSync.get()
                 : nullptr) {
    if (sync)
      previous = sync->suspend(true);
  }
  NativeWritersSuspended(const NativeWritersSuspended &) = delete;
  NativeWritersSuspended &operator=(const NativeWritersSuspended &) = delete;
  ~NativeWritersSuspended() {
    if (sync)
      sync->resume(previous);
  }

private:
  NativeRangeSync *sync;
  NativeRangeSync::Suspension previous{};
};

#endif
