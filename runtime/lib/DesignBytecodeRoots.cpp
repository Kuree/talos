//===- DesignBytecodeRoots.cpp - Bytecode managed roots -----------------===//

#include "DesignBytecodeRoots.h"
#include "ProcessValidation.h"

#include <algorithm>
#include <cstring>

namespace {

using namespace talos::designbytecode;

void visitManagedWord(const uint8_t *address, ManagedRootVisit visit,
                      void *visitorEnvironment) {
  talos_rt_managed_word_v1 word = 0;
  std::memcpy(&word, address, sizeof(word));
  if (word == 0 || (word & 3) != 0)
    return;
  if (talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word))
    visit(visitorEnvironment, &object);
}

} // namespace

namespace talos::designbytecode {

void ScopedBytecodeFrameRoots::enumerate(void *environment,
                                         ManagedRootVisit visit,
                                         void *visitorEnvironment) {
  auto *roots = static_cast<ScopedBytecodeFrameRoots::Roots *>(environment);
  if (!roots || !roots->image || !roots->frame || !visit)
    return;
  for (uint32_t index = 0; index != roots->frame->function.layoutCount;
       ++index) {
    Layout layout = layoutAt(*roots->image, roots->frame->function, index);
    if (layout.kind == TALOS_RT_DBREG_STRING) {
      visitManagedWord(roots->frame->data + layout.offset, visit,
                       visitorEnvironment);
      continue;
    }
    if (layout.kind != TALOS_RT_DBREG_MANAGED &&
        layout.kind != TALOS_RT_DBREG_MANAGED_REF &&
        layout.kind != TALOS_RT_DBREG_ARGUMENT_REF)
      continue;
    visitManagedWord(roots->frame->data + layout.offset, visit,
                     visitorEnvironment);
  }
}

bool frameCanHoldManaged(const Image &image, const Function &function) {
  for (uint32_t index = 0; index != function.layoutCount; ++index) {
    uint8_t kind = layoutAt(image, function, index).kind;
    if (kind == TALOS_RT_DBREG_MANAGED || kind == TALOS_RT_DBREG_MANAGED_REF ||
        kind == TALOS_RT_DBREG_ARGUMENT_REF || kind == TALOS_RT_DBREG_STRING)
      return true;
  }
  return false;
}

ScopedBytecodeFrameRoots::ScopedBytecodeFrameRoots(const Image &image,
                                                   Frame &frame,
                                                   talos_rt_context *context,
                                                   int knownManaged)
    : roots{&image, &frame} {
  auto scan = [&] { return frameCanHoldManaged(image, frame.function); };
  bool hasManaged = false;
  // The context's validated image caches the answer per function.
  if (knownManaged >= 0) {
    hasManaged = knownManaged != 0;
  } else if (context && context->designBytecodeImageValidated &&
             context->designBytecodeImage.data == image.data &&
             frame.functionIndex < image.functionCount) {
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto &flags = context->designBytecodeManagedFrames;
    if (flags.size() != image.functionCount)
      flags.assign(static_cast<size_t>(image.functionCount), 0);
    uint8_t &flag = flags[frame.functionIndex];
    if (flag == 0)
      flag = scan() ? 2 : 1;
    hasManaged = flag == 2;
  } else {
    hasManaged = scan();
  }
  if (!hasManaged)
    return;
  lane = talos_rt_v1_gc_current_lane(context);
  status = lane
               ? talos_rt_managed_roots_push(lane, &provider, enumerate, &roots)
               : TALOS_RT_INVALID_LIFECYCLE;
  pushed = status == TALOS_RT_OK;
}

ScopedBytecodeFrameRoots::~ScopedBytecodeFrameRoots() {
  if (pushed)
    (void)talos_rt_managed_roots_pop(lane, &provider);
}

} // namespace talos::designbytecode

using namespace talos::designbytecode;

void talos_rt_enumerate_design_managed_roots(
    talos_rt_context *context, ManagedRootVisit visit,
    void *visitorEnvironment) noexcept {
  if (!context || !visit)
    return;
  TALOS_RT_TRY {
    bool hasBytecode =
        context->execution &&
        (context->execution->flags & TALOS_RT_EXECUTION_HAS_BYTECODE) != 0;
    Image image;
    if (hasBytecode) {
      talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
      hasBytecode =
          loadValidatedImage(entry, context, image, /*inventoryOnly=*/true);
    }
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    // Preponed capture runs on the scheduler thread under the same mutex.
    // The collector reads resolved snapshot offsets, not live root slots.
    if (const auto &plan = context->sampledCapturePlan) {
      for (const auto &root : plan->managedRoots) {
        auto word = talos_rt_v1_gc_candidate_root(
            context,
            talos_rt_sampled_managed_root_at(context, root.snapshotBitOffset),
            root.kindMask);
        visitManagedWord(reinterpret_cast<const uint8_t *>(&word), visit,
                         visitorEnvironment);
      }
      for (auto &slot : plan->containerSlots)
        if (slot.snapshotObject)
          visit(visitorEnvironment, &slot.snapshotObject);
    }
    for (auto &[id, state] : context->nativeAutomaticStates) {
      (void)id;
      if (state.managedRootRegistered)
        visit(visitorEnvironment, &state.managedValue);
      for (uint64_t offset : state.managedRootByteOffsets) {
        if (offset > state.value.size() ||
            sizeof(talos_rt_managed_word_v1) > state.value.size() - offset)
          continue;
        visitManagedWord(state.value.data() + offset, visit,
                         visitorEnvironment);
      }
      for (const NativeAutomaticState::CandidateRoot &root :
           state.candidateRootByteOffsets) {
        if (root.byteOffset > state.value.size() ||
            sizeof(talos_rt_managed_word_v1) >
                state.value.size() - root.byteOffset)
          continue;
        talos_rt_managed_word_v1 word = 0;
        std::memcpy(&word, state.value.data() + root.byteOffset, sizeof(word));
        word = talos_rt_v1_gc_candidate_root(context, word, root.allowedKinds);
        if (talos_rt_object_v1 *object =
                talos_rt_object_from_managed_word(word)) {
          visit(visitorEnvironment, &object);
        }
      }
    }
    for (auto &[identity, fields] : context->managedOverrides) {
      (void)identity;
      for (auto &[offset, state] : fields) {
        (void)offset;
        if (state.forceActive)
          for (talos_rt_object_v1 *&root : state.forceRoots)
            visit(visitorEnvironment, &root);
        if (state.assignActive)
          for (talos_rt_object_v1 *&root : state.assignRoots)
            visit(visitorEnvironment, &root);
      }
    }
    if (context->coverage) {
      for (auto &[handle, instance] : context->coverage->instances) {
        (void)handle;
        for (auto &[id, formal] : instance.formals) {
          (void)id;
          if (formal.kind == TALOS_RT_FUNCTIONAL_VALUE_STRING)
            visitManagedWord(reinterpret_cast<const uint8_t *>(&formal.payload),
                             visit, visitorEnvironment);
          else if ((formal.kind ==
                        TALOS_RT_FUNCTIONAL_VALUE_MANAGED_CONTAINER ||
                    formal.kind ==
                        TALOS_RT_FUNCTIONAL_VALUE_MANAGED_AGGREGATE ||
                    formal.kind == TALOS_RT_FUNCTIONAL_VALUE_CLASS_HANDLE ||
                    formal.kind == TALOS_RT_FUNCTIONAL_VALUE_SEMAPHORE ||
                    formal.kind == TALOS_RT_FUNCTIONAL_VALUE_MAILBOX) &&
                   formal.owner)
            visit(visitorEnvironment, &formal.owner);
          else if (formal.kind == TALOS_RT_FUNCTIONAL_VALUE_ARGUMENT_REF &&
                   formal.argumentRefKind != 0 && formal.owner)
            visit(visitorEnvironment, &formal.owner);
        }
      }
      if (context->coverage->blockEvents)
        for (auto &[id, registration] :
             context->coverage->blockEvents->registrations) {
          (void)id;
          if (!registration)
            continue;
          if (registration->receiver)
            visit(visitorEnvironment, &registration->receiver);
          const talos_rt_observer_descriptor_v1 *descriptor =
              talos::process::findObserverDescriptor(
                  registration->execution, registration->observerCodeUnitID);
          if (!descriptor ||
              descriptor->capture_count != registration->captures.size())
            continue;
          for (uint32_t index = 0; index != descriptor->capture_count;
               ++index) {
            uint32_t kind = descriptor->capture_abi[index].kind;
            talos_rt_computed_capture_v1 &capture =
                registration->captures[index];
            if (kind != TALOS_RT_OBSERVER_CAPTURE_MANAGED &&
                !(kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF &&
                  capture.payload1 != 0))
              continue;
            talos_rt_object_v1 *object =
                talos_rt_object_from_managed_word(capture.stable_id);
            if (!object)
              continue;
            visit(visitorEnvironment, &object);
            capture.stable_id = talos_rt_managed_word_from_object(object);
          }
        }
    }
    for (talos_rt_process_instance_v1 *instance :
         context->managedRootProcesses) {
      if (!instance || !instance->descriptor ||
          !instance->descriptor->frame_layout || !instance->frame)
        continue;
      const talos_rt_frame_layout_v1 &layout =
          *instance->descriptor->frame_layout;
      for (uint32_t index = 0; index != layout.field_count; ++index) {
        const talos_rt_frame_field_v1 &field = layout.fields[index];
        if (field.flags != TALOS_RT_FRAME_MANAGED_ROOT &&
            field.flags != TALOS_RT_FRAME_CANDIDATE_ROOT)
          continue;
        uint8_t *address =
            static_cast<uint8_t *>(instance->frame) + field.offset;
        if (field.flags == TALOS_RT_FRAME_MANAGED_ROOT) {
          visitManagedWord(address, visit, visitorEnvironment);
        } else {
          talos_rt_managed_word_v1 word = 0;
          std::memcpy(&word, address, sizeof(word));
          word = talos_rt_v1_gc_candidate_root(context, word, field.reserved);
          if (talos_rt_object_v1 *object =
                  talos_rt_object_from_managed_word(word)) {
            visit(visitorEnvironment, &object);
          }
        }
      }
    }
    auto visitManagedWait = [&](uint32_t suspendKind,
                                const talos_rt_wait_record_v1 *wait) {
      if ((suspendKind != TALOS_RT_SUSPEND_SEMAPHORE &&
           suspendKind != TALOS_RT_SUSPEND_MAILBOX) ||
          !wait || wait->count != 1)
        return;
      const auto *entries = reinterpret_cast<const talos_rt_wait_entry_v1 *>(
          reinterpret_cast<const uint8_t *>(wait) + sizeof(*wait));
      talos_rt_managed_word_v1 word = entries[0].stable_id;
      talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
      if (talos_rt_managed_word_from_object(object) != word)
        return;
      visit(visitorEnvironment, &object);
    };
    auto visitComputedWait = [&](uint32_t suspendKind,
                                 const talos_rt_wait_record_v1 *record,
                                 uint64_t available) {
      if (suspendKind != TALOS_RT_SUSPEND_OBSERVER || !record ||
          !context->execution)
        return;
      const auto *wait =
          reinterpret_cast<const talos_rt_computed_wait_record_v1 *>(record);
      if (!talos_rt_validate_computed_wait_record(context->execution, wait,
                                                  available))
        return;
      const auto *observers =
          talos::process::computedWaitSpan<talos_rt_computed_observer_v1>(
              wait, wait->observers_offset, wait->observer_count);
      const auto *captures =
          talos::process::computedWaitSpan<talos_rt_computed_capture_v1>(
              wait, wait->captures_offset, wait->capture_count);
      if (!observers || !captures)
        return;
      for (uint32_t observerIndex = 0; observerIndex != wait->observer_count;
           ++observerIndex) {
        const talos_rt_computed_observer_v1 &observer =
            observers[observerIndex];
        const talos_rt_observer_descriptor_v1 *descriptor =
            talos::process::findObserverDescriptor(context->execution,
                                                   observer.code_unit_id);
        if (!descriptor)
          continue;
        for (uint32_t captureIndex = 0; captureIndex != observer.capture_count;
             ++captureIndex) {
          uint32_t kind = descriptor->capture_abi[captureIndex].kind;
          const auto &capture = captures[observer.capture_begin + captureIndex];
          if (kind != TALOS_RT_OBSERVER_CAPTURE_MANAGED &&
              !(kind == TALOS_RT_OBSERVER_CAPTURE_ARGUMENT_REF &&
                (capture.payload1 == 1 || capture.payload1 == 2)))
            continue;
          talos_rt_managed_word_v1 word = capture.stable_id;
          talos_rt_object_v1 *object = talos_rt_object_from_managed_word(word);
          if (talos_rt_managed_word_from_object(object) != word)
            continue;
          visit(visitorEnvironment, &object);
        }
      }
    };
    for (const ScheduledProcess &process : context->scheduledProcesses)
      if (process.instance) {
        const talos_rt_wait_record_v1 *wait =
            talos::process::currentWait(process);
        visitManagedWait(process.suspendKind, wait);
        visitComputedWait(process.suspendKind, wait, process.waitSize);
      }
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
      if (task.terminated || task.waitSize < sizeof(talos_rt_wait_record_v1) ||
          task.waitOffset > task.scratchOffset ||
          task.waitSize > task.scratchOffset - task.waitOffset)
        continue;
      const auto *wait = reinterpret_cast<const talos_rt_wait_record_v1 *>(
          task.frame.data() + task.waitOffset);
      visitManagedWait(task.suspendKind, wait);
      visitComputedWait(task.suspendKind, wait, task.waitSize);
    }
    for (ScheduledNBA &update : context->scheduledNBAs)
      if (update.managedValue)
        visit(visitorEnvironment, &update.rootedManaged);
      else if (update.stringValue)
        visitManagedWord(
            reinterpret_cast<const uint8_t *>(&update.rootedString), visit,
            visitorEnvironment);
    for (ScheduledDesignNBA &update : context->scheduledDesignNBAs)
      if (update.stringValue)
        visitManagedWord(
            reinterpret_cast<const uint8_t *>(&update.rootedString), visit,
            visitorEnvironment);
    if (!hasBytecode)
      return;
    auto visitActivation = [&](uint32_t functionIndex,
                               const std::vector<uint8_t> &frame,
                               uint64_t scratchOffset) {
      if (functionIndex >= image.functionCount)
        return;
      Function function = functionAt(image, functionIndex);
      uint64_t canonicalSize = std::min<uint64_t>(scratchOffset, frame.size());
      auto visitOffset = [&](uint64_t offset) {
        if (offset > canonicalSize ||
            sizeof(talos_rt_managed_word_v1) > canonicalSize - offset)
          return;
        visitManagedWord(frame.data() + offset, visit, visitorEnvironment);
      };
      const auto [firstCapture, endCapture] =
          processCaptures(image, functionIndex, function);
      for (uint64_t index = firstCapture; index != endCapture; ++index) {
        CaptureRecord capture = captureAt(image, index);
        if (capture.argument >= function.layoutCount ||
            capture.valueOffset == UINT64_MAX)
          continue;
        uint8_t kind = layoutAt(image, function, capture.argument).kind;
        if (kind == TALOS_RT_DBREG_STRING) {
          if (capture.valueOffset <= canonicalSize &&
              sizeof(talos_rt_managed_word_v1) <=
                  canonicalSize - capture.valueOffset)
            visitManagedWord(frame.data() + capture.valueOffset, visit,
                             visitorEnvironment);
        } else if (kind == TALOS_RT_DBREG_MANAGED ||
                   kind == TALOS_RT_DBREG_MANAGED_REF ||
                   kind == TALOS_RT_DBREG_ARGUMENT_REF)
          visitOffset(capture.valueOffset);
      }
      // Executed functions keep their decoded instructions.
      const std::vector<Instruction> *decoded =
          context->designBytecodeImage.data == image.data &&
                  functionIndex < context->designBytecodeInstructions.size() &&
                  context->designBytecodeInstructions[functionIndex].size() ==
                      function.instructionCount
              ? &context->designBytecodeInstructions[functionIndex]
              : nullptr;
      uint64_t end = function.firstInstruction + function.instructionCount;
      for (uint64_t pc = function.firstInstruction; pc != end; ++pc) {
        Instruction instruction =
            decoded ? (*decoded)[pc - function.firstInstruction]
                    : instructionAt(image, pc);
        if (instruction.opcode == TALOS_RT_DB_FRAME_ROOT ||
            instruction.opcode == TALOS_RT_DB_CLEAR_FRAME_ROOT) {
          if (instruction.immediate <= canonicalSize &&
              sizeof(talos_rt_managed_word_v1) <=
                  canonicalSize - instruction.immediate) {
            const uint8_t *address = frame.data() + instruction.immediate;
            if (instruction.flags == 0) {
              visitManagedWord(address, visit, visitorEnvironment);
            } else {
              talos_rt_managed_word_v1 word = 0;
              std::memcpy(&word, address, sizeof(word));
              word = talos_rt_v1_gc_candidate_root(context, word,
                                                   instruction.destination);
              if (talos_rt_object_v1 *object =
                      talos_rt_object_from_managed_word(word)) {
                visit(visitorEnvironment, &object);
              }
            }
          }
          continue;
        }
        if (instruction.opcode != TALOS_RT_DB_STORE_FRAME ||
            instruction.source0 >= function.layoutCount)
          continue;
        uint8_t kind = layoutAt(image, function, instruction.source0).kind;
        if (kind == TALOS_RT_DBREG_STRING) {
          if (instruction.immediate <= canonicalSize &&
              sizeof(talos_rt_managed_word_v1) <=
                  canonicalSize - instruction.immediate)
            visitManagedWord(frame.data() + instruction.immediate, visit,
                             visitorEnvironment);
        } else if (kind == TALOS_RT_DBREG_MANAGED ||
                   kind == TALOS_RT_DBREG_MANAGED_REF ||
                   kind == TALOS_RT_DBREG_ARGUMENT_REF)
          visitOffset(instruction.immediate);
      }
    };
    auto visitCallers = [&](const ScheduledDesignTask &task) {
      for (const DesignActivation &caller : task.callers)
        visitActivation(caller.function, caller.frame, caller.scratchOffset);
    };
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks) {
      if (task.terminated)
        continue;
      visitActivation(task.function, task.frame, task.scratchOffset);
      visitCallers(task);
    }
    // A running activation registers its own frame (ScopedBytecodeFrameRoots).
    for (const talos_rt_context::RunningDesignTask *running =
             context->runningDesignTasks;
         running; running = running->outer)
      visitCallers(running->task);
  }
  TALOS_RT_CATCH_ALL {
    // The image was validated when the context was created. A collector cannot
    // report through the C ABI, so malformed or concurrently destroyed state
    // is conservatively ignored here and is diagnosed by its owning entry.
  }
}
