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
    if (NativeRangeSync *sync = context->nativeWriterTracker)
      sync->markBits(bitOffset, bitWidth);
}
// Brackets a call into generated code that may store into the generated
// planes: an actor's entries, the NBA commit, or any other generated entry
// (open), the coordinator's included. The runtime may run while the call is
// in progress, as in a callback, and import then. While the planes are one
// image the writer is only counted, and while no VPI application can run
// (nativeWriterTracker is null) not even that: the planes stay one image
// until an application's VPI call separates them. The context mutex is not
// required, as for the call.
enum class NativeWriter { Actor, NBACommit, Open };
class NativeWriterScope {
public:
  __attribute__((always_inline))
  NativeWriterScope(talos_rt_context *context, NativeWriter writer,
                    uint32_t actorSlot = UINT32_MAX)
      : context(context),
        sync(context ? context->nativeWriterTracker : nullptr) {
    if (!sync)
      return;
    tracked = !context->stateValue.shared();
    if (__builtin_expect(tracked, 0))
      enter(writer, actorSlot);
    else
      sync->enterShared();
  }
  NativeWriterScope(const NativeWriterScope &) = delete;
  NativeWriterScope &operator=(const NativeWriterScope &) = delete;
  __attribute__((always_inline)) ~NativeWriterScope() {
    if (!sync)
      return;
    bool separated = !context->stateValue.shared();
    if (__builtin_expect(tracked || separated, 0))
      leave(separated);
    else
      sync->leaveShared(false);
  }

private:
  __attribute__((noinline, cold)) void enter(NativeWriter writer,
                                             uint32_t actorSlot) {
    sync->enter(writer == NativeWriter::Actor       ? sync->actor(actorSlot)
                : writer == NativeWriter::NBACommit ? sync->nbaCommit
                                                    : NativeRangeSync::whole);
  }
  __attribute__((noinline, cold)) void leave(bool separated) {
    if (tracked)
      sync->leave(separated);
    else
      sync->leaveShared(separated);
  }

  talos_rt_context *context;
  NativeRangeSync *sync;
  bool tracked = false;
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
                 ? context->nativeWriterTracker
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
