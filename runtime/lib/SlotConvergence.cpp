//===- SlotConvergence.cpp - A limit for one time slot --------------------===//

#include "SlotConvergence.h"

#include "ProcessContext.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <unordered_map>

namespace {
// Steps of a time slot before its runs are counted for each process.
constexpr uint64_t kWatchStart = 1'000'000;
constexpr size_t kReportedProcesses = 5;
// The report also names what was ready in the generated coordinator in so many
// rounds before the limit.
constexpr uint64_t kLastRounds = 100;
constexpr uint64_t kSamplesToLimit = 1024;
constexpr uint64_t kMostSampledRounds = 65'536;
// The last hundredth of the limit is counted round by round.
constexpr uint64_t kCountedShare = 100;

uint64_t watchStart(const talos_rt_context *context) {
  return context->convergeLimit ? kWatchStart : UINT64_MAX;
}

// The counts of the current time slot; those of an earlier one are void.
SlotRuns *currentRuns(talos_rt_context *context) {
  if (!context->slotRuns)
    context->slotRuns = std::make_unique<SlotRuns>();
  SlotRuns &runs = *context->slotRuns;
  if (runs.generation == 0 || runs.time != context->schedulerTime) {
    runs.time = context->schedulerTime;
    ++runs.generation;
    runs.spawned.clear();
    runs.spawnedIndices.clear();
    runs.sampling = 1;
    runs.countsEachRound = false;
    runs.callbacks.clear();
    std::fill(runs.owners.begin(), runs.owners.end(), 0);
    std::fill(runs.lastReady.begin(), runs.lastReady.end(), 0);
  }
  return &runs;
}

// Generated loops can take many time slots without entering one here, which
// is what starts the count of steps again. Then the steps so far say nothing
// about this slot: watch it from now on.
bool beginsWatch(talos_rt_context *context) {
  if (context->schedulerPreponedTime == context->schedulerTime ||
      (context->slotRuns && context->slotRuns->generation &&
       context->slotRuns->time == context->schedulerTime))
    return false;
  currentRuns(context);
  uint64_t start = watchStart(context);
  context->schedulerSlotWatch =
      context->schedulerSlotProgress > UINT64_MAX - start
          ? UINT64_MAX
          : context->schedulerSlotProgress + start;
  return true;
}

talos_rt_status countRun(talos_rt_context *context, uint64_t &runs) {
  if (!context->convergeLimit || ++runs < context->convergeLimit)
    return TALOS_RT_OK;
  return context->schedulerStatus = TALOS_RT_NOT_CONVERGED;
}

template <typename Count>
talos_rt_status counted(talos_rt_context *context, Count count) {
  TALOS_RT_TRY {
    return beginsWatch(context) ? TALOS_RT_OK : count(*currentRuns(context));
  }
  TALOS_RT_CATCH_ALL {
    return context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

// Count work that can repeat without a step of the scheduler. It counts its own
// steps: the first million of a slot are free, as for the scheduler's.
template <typename Count>
talos_rt_status countUnscheduled(talos_rt_context *context, Count count) {
  if (!context->convergeLimit)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    if (!context->slotRuns)
      context->slotRuns = std::make_unique<SlotRuns>();
    SlotRuns &runs = *context->slotRuns;
    if (runs.unscheduledTime != context->schedulerTime) {
      runs.unscheduledTime = context->schedulerTime;
      runs.unscheduled = 0;
    }
    if (++runs.unscheduled <= kWatchStart)
      return TALOS_RT_OK;
    return count(*currentRuns(context));
  }
  TALOS_RT_CATCH_ALL {
    return context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
  }
}

// The names that talos_rt_v1_context_set_process_sources gave.
class ProcessNames {
public:
  explicit ProcessNames(const talos_rt_context *context) : context(context) {
    for (uint64_t index = 0; index != context->processSourceCount; ++index)
      indices.emplace(context->processSourceIDs[index], index);
  }
  std::string operator()(uint64_t stableID) const {
    auto found = indices.find(stableID);
    if (found == indices.end())
      return "process " + std::to_string(stableID);
    const uint32_t *name = context->processSourceNames + 2 * found->second;
    const char *texts = context->processSourceTexts;
    return std::string(texts + name[0]) + " (" + (texts + name[1]) + ")";
  }

private:
  const talos_rt_context *context;
  std::unordered_map<uint64_t, uint64_t> indices;
};

// The rounds that one sample stands for on average.
uint64_t sampledRounds(const talos_rt_context *context) {
  return std::clamp<uint64_t>(context->convergeLimit / kSamplesToLimit, 1,
                              kMostSampledRounds);
}

// Count `rounds` runs of the first owner that is ready in the generated
// coordinator: the one that it runs next. Where none is ready the coordinator
// only commits, and the rounds are nobody's runs.
talos_rt_status countGeneratedRuns(talos_rt_context *context, SlotRuns &runs,
                                   uint64_t rounds) {
  const talos_rt_native_schedule_plan *plan = context->nativeSchedulePlan;
  if (!plan || !context->convergeLimit)
    return TALOS_RT_OK;
  // Calls `visit` with each word of the ready set until it returns false. The
  // kernels number their bits in one space and can share the words.
  auto forEachWord = [&](auto visit) {
    const uint64_t *previous = nullptr;
    for (uint64_t index = 0; index != plan->clock_kernel_count; ++index) {
      const talos_rt_native_clock_kernel &kernel = plan->clock_kernels[index];
      if (kernel.ingress_mask == previous)
        continue;
      previous = kernel.ingress_mask;
      for (uint32_t word = 0; word != kernel.ingress_word_count; ++word)
        if (kernel.ingress_mask[word] &&
            !visit(word, kernel.ingress_mask[word]))
          break;
    }
  };
  uint32_t first = UINT32_MAX;
  forEachWord([&](uint32_t word, uint64_t bits) {
    first = std::min(first, word * 64 + uint32_t(__builtin_ctzll(bits)));
    return false;
  });
  if (first == UINT32_MAX)
    return TALOS_RT_OK;
  if (first >= runs.owners.size())
    runs.owners.resize(size_t{first} + 1);
  uint64_t &count = runs.owners[first];
  if (rounds > 1) {
    // A sample is an estimate, so it brings no owner to the limit.
    const uint64_t most =
        context->convergeLimit - context->convergeLimit / kCountedShare;
    if (count < most)
      count += std::min(rounds, most - count);
    runs.countsEachRound |= count >= most;
    return TALOS_RT_OK;
  }
  if (context->convergeLimit - count <= kLastRounds)
    forEachWord([&](uint32_t word, uint64_t bits) {
      if (word >= runs.lastReady.size())
        runs.lastReady.resize(size_t{word} + 1);
      runs.lastReady[word] |= bits;
      return true;
    });
  return countRun(context, count);
}

talos_rt_status countProcessRun(talos_rt_context *context, SlotRuns &runs,
                                ProcessSlotRuns &process) {
  if (process.generation != runs.generation)
    process = {runs.generation, 0, 0};
  return countRun(context, process.spawned
                               ? runs.spawned[process.spawned - 1].runs
                               : process.runs);
}

// The process that runs, and whether it is the one that starts the design.
std::pair<const ProcessSlotRuns *, bool>
runningProcess(const talos_rt_context *context) {
  const uint64_t token = context->activeLogicalProcessToken;
  if (token & TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG) {
    auto found = context->scheduledProcessIndices.find(
        token & ~TALOS_RT_LOGICAL_PROCESS_NATIVE_TAG);
    if (found == context->scheduledProcessIndices.end() ||
        found->second >= context->scheduledProcesses.size())
      return {nullptr, false};
    const ScheduledProcess &process =
        context->scheduledProcesses[found->second];
    return {&process.slotRuns, process.rootProcess};
  }
  if (const ScheduledDesignTask *task = context->activeDesignTask;
      task && task->id == token)
    return {&task->slotRuns, false};
  return {nullptr, false};
}
} // namespace

void talos_rt_set_converge_limit_unlocked(talos_rt_context *context,
                                          uint64_t limit) {
  context->convergeLimit = limit;
  context->schedulerSlotWatchStart = watchStart(context);
  context->schedulerSlotWatch = context->schedulerSlotWatchStart;
}

talos_rt_status
talos_rt_note_spawn_unlocked(talos_rt_context *context,
                             const talos_rt_process_descriptor_v1 *descriptor,
                             uint32_t function, ProcessSlotRuns &process) {
  // A process of the design's own (IEEE 1800-2023 9.2) counts for itself.
  const auto [spawner, startsDesign] = runningProcess(context);
  if (!context->activeLogicalProcessToken || startsDesign)
    return TALOS_RT_OK;
  return counted(context, [&, spawner = spawner](SlotRuns &runs) {
    SlotRuns::Spawned group;
    group.root = context->activeLogicalProcessToken;
    group.descriptor = descriptor;
    group.function = function;
    if (spawner && spawner->generation == runs.generation && spawner->spawned) {
      group.spawner = spawner->spawned;
      group.root = runs.spawned[spawner->spawned - 1].root;
    }
    // Recursion: the group of the nearest process with this body.
    for (uint32_t at = group.spawner; at; at = runs.spawned[at - 1].spawner)
      if (runs.spawned[at - 1].descriptor == descriptor &&
          runs.spawned[at - 1].function == function) {
        process = {runs.generation, 0, at};
        return TALOS_RT_OK;
      }
    if (runs.spawned.size() >= UINT32_MAX - 1)
      return TALOS_RT_OK;
    auto [entry, inserted] = runs.spawnedIndices.try_emplace(
        {group.root, group.spawner, descriptor, function},
        static_cast<uint32_t>(runs.spawned.size() + 1));
    if (inserted) {
      TALOS_RT_TRY { runs.spawned.push_back(group); }
      TALOS_RT_CATCH_ALL {
        runs.spawnedIndices.erase(entry);
        TALOS_RT_RETHROW;
      }
    }
    process = {runs.generation, 0, entry->second};
    return TALOS_RT_OK;
  });
}

talos_rt_status talos_rt_count_process_run_unlocked(talos_rt_context *context,
                                                    ScheduledProcess &process) {
  return counted(context, [&](SlotRuns &runs) {
    return countProcessRun(context, runs, process.slotRuns);
  });
}

talos_rt_status
talos_rt_count_design_task_run_unlocked(talos_rt_context *context,
                                        ScheduledDesignTask &task) {
  return counted(context, [&](SlotRuns &runs) {
    return countProcessRun(context, runs, task.slotRuns);
  });
}

talos_rt_status
talos_rt_count_value_change_unlocked(talos_rt_context *context) {
  return countUnscheduled(context, [&](SlotRuns &runs) {
    return countRun(context, runs.callbacks["cbValueChange"]);
  });
}

talos_rt_status talos_rt_count_evaluation_unlocked(talos_rt_context *context,
                                                   ProcessSlotRuns &process) {
  if (countsSlotRuns(context))
    return counted(context, [&](SlotRuns &runs) {
      return countProcessRun(context, runs, process);
    });
  return countUnscheduled(context, [&](SlotRuns &runs) {
    return countProcessRun(context, runs, process);
  });
}

talos_rt_status talos_rt_count_callback_run_unlocked(talos_rt_context *context,
                                                     const char *reason) {
  return counted(context, [&](SlotRuns &runs) {
    return countRun(context, runs.callbacks[reason]);
  });
}

talos_rt_status
talos_rt_count_coordinator_run_unlocked(talos_rt_context *context) {
  return counted(context, [&](SlotRuns &runs) {
    return countGeneratedRuns(context, runs, 1);
  });
}

extern "C" int64_t
talos_rt_v1_scheduler_count_generated_runs(talos_rt_context *context) {
  if (!context)
    return -int64_t{TALOS_RT_INVALID_ARGUMENT};
  TALOS_RT_TRY {
    ContextMutexLock lock(context);
    if (!context->convergeLimit)
      return INT64_MAX;
    SlotRuns &runs = *currentRuns(context);
    // Owners that become ready in a fixed order would always meet a fixed
    // number of rounds at the same owner, which would get the count of all.
    uint64_t rounds = runs.countsEachRound ? 1 : sampledRounds(context);
    if (rounds > 1) {
      runs.sampling = runs.sampling * UINT32_C(1664525) + UINT32_C(1013904223);
      rounds = rounds / 2 + (uint64_t{runs.sampling} * rounds >> 32);
    }
    const talos_rt_status status = countGeneratedRuns(context, runs, rounds);
    return status == TALOS_RT_OK ? static_cast<int64_t>(rounds)
                                 : -int64_t{status};
  }
  TALOS_RT_CATCH_ALL {
    context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return -int64_t{TALOS_RT_OUT_OF_MEMORY};
  }
}

extern "C" talos_rt_status talos_rt_v1_context_set_process_sources(
    talos_rt_context *context, const uint64_t *ids, const uint32_t *names,
    const char *texts, uint64_t count) {
  if (!context || (count && (!ids || !names || !texts)))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  context->processSourceIDs = ids;
  context->processSourceNames = names;
  context->processSourceTexts = texts;
  context->processSourceCount = count;
  return TALOS_RT_OK;
}

extern "C" talos_rt_status talos_rt_v1_context_set_net_names(
    talos_rt_context *context, const uint64_t *offsets, const uint32_t *names,
    const char *texts, uint64_t count) {
  if (!context || (count && (!offsets || !names || !texts)))
    return TALOS_RT_INVALID_ARGUMENT;
  ContextMutexLock lock(context);
  context->netNameOffsets = offsets;
  context->netNames = names;
  context->netNameTexts = texts;
  context->netNameCount = count;
  return TALOS_RT_OK;
}

std::string
talos_rt_describe_running_process_unlocked(const talos_rt_context *context) {
  uint64_t id = 0;
  if (const talos_rt_process_instance_v1 *process =
          context->activeNativeProcess) {
    id = process->descriptor->handle.id;
  } else if (const ScheduledDesignTask *task = context->activeDesignTask) {
    id = talos::designbytecode::functionAt(context->designBytecodeImage,
                                           task->callers.empty()
                                               ? task->function
                                               : task->callers.front().function)
             .id;
  }
  const uint64_t *end = context->processSourceIDs + context->processSourceCount;
  if (!id || std::find(context->processSourceIDs, end, id) == end)
    return {};
  return ProcessNames(context)(id);
}

void talos_rt_report_not_converged_unlocked(talos_rt_context *context) {
  ProcessNames describe(context);
  // Far fewer runs than the limit are no part of the loop: such a process only
  // happened to run after the count began.
  uint64_t fewest = context->convergeLimit / 100;
  // By name, since the instances of one fork statement share theirs.
  std::map<std::string, uint64_t> counts;
  if (context->slotRuns) {
    const SlotRuns &runs = *context->slotRuns;
    auto add = [&](uint64_t count, std::string text) {
      if (count < fewest)
        return;
      uint64_t &most = counts[std::move(text)];
      most = std::max(most, count);
    };
    auto addProcess = [&](uint64_t count,
                          const talos_rt_process_instance_v1 *process) {
      if (count && count >= fewest && process)
        add(count, describe(process->descriptor->handle.id));
    };
    auto functionID = [&](uint32_t function) {
      return talos::designbytecode::functionAt(context->designBytecodeImage,
                                               function)
          .id;
    };
    // A process in a task goes by its own name.
    for (const ScheduledProcess &process : context->scheduledProcesses)
      if (process.slotRuns.generation == runs.generation)
        addProcess(process.slotRuns.runs, process.callers.empty()
                                              ? process.instance
                                              : process.callers.front());
    auto addTask = [&](const ScheduledDesignTask &task) {
      if (task.slotRuns.generation == runs.generation && task.slotRuns.runs)
        add(task.slotRuns.runs,
            describe(functionID(task.callers.empty()
                                    ? task.function
                                    : task.callers.front().function)));
    };
    for (const ScheduledDesignTask &task : context->scheduledDesignTasks)
      addTask(task);
    for (const SlotRuns::Spawned &group : runs.spawned)
      if (group.runs)
        add(group.runs,
            describe(group.descriptor ? group.descriptor->handle.id
                                      : functionID(group.function)));
    for (const auto &[reason, count] : runs.callbacks)
      add(count, std::string(reason) + " callbacks");
    if (const auto *plan = context->nativeSchedulePlan) {
      auto addOwner = [&](uint32_t bit, uint32_t slot) {
        uint64_t count = bit < runs.owners.size() ? runs.owners[bit] : 0;
        // Only the first ready owner of a round was counted.
        if (bit / 64 < runs.lastReady.size() &&
            (runs.lastReady[bit / 64] >> (bit % 64) & 1))
          count = std::max(count, context->convergeLimit - 1);
        if (slot < context->nativeScheduleActors.size())
          addProcess(count, context->nativeScheduleActors[slot]);
      };
      for (uint64_t index = 0; index != plan->merged_fragment_count; ++index)
        addOwner(plan->merged_fragments[index].bit,
                 plan->merged_fragments[index].actor_slot);
      // One owner can run the bodies of several processes.
      for (uint64_t index = 0; index != plan->fanout_entry_count; ++index)
        if (const auto &entry = plan->fanout_entries[index];
            (entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK) ==
            TALOS_RT_FANOUT_DIRECT)
          addOwner(entry.merged_bit, entry.actor_slot);
    }
  }
  std::vector<std::pair<std::string, uint64_t>> entries(counts.begin(),
                                                        counts.end());
  std::stable_sort(
      entries.begin(), entries.end(),
      [](const auto &a, const auto &b) { return a.second > b.second; });
  if (entries.size() > kReportedProcesses)
    entries.resize(kReportedProcesses);
  std::fprintf(stderr,
               "error: the design did not converge at time %" PRIu64
               ": a process ran %" PRIu64 " times without time advancing\n",
               context->schedulerTime, context->convergeLimit);
  for (const auto &[text, count] : entries)
    std::fprintf(stderr, "  still running: %s\n", text.c_str());
  std::fprintf(stderr,
               "  This is a limit, not a proof that it never converges. "
               "--converge-limit=N raises it, 0 turns it off.\n");
}
