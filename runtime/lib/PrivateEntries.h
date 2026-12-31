//===- PrivateEntries.h - Entries only generated code calls -----*- C++ -*-===//
//
// Runtime entries that generated code calls but the public headers do not
// declare. The compiler's native runtime catalog
// (include/talos/Dialect/Native/NativeRuntimeEntries.def) declares calls to
// them with its own prototypes; its build-time check
// (test/Support/NativeRuntimePrototypeTest.cpp) compares those with these.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_RUNTIME_LIB_PRIVATEENTRIES_H
#define TALOS_RUNTIME_LIB_PRIVATEENTRIES_H

#include "talos/Runtime/Runtime.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

talos_rt_status talos_rt_v1_check_postponed(talos_rt_context *context,
                                            talos_rt_object_v1 *owner,
                                            uint64_t payload, uint32_t managed,
                                            const char *message);

// A property whose value a sampled expression reads (16.5.1).
talos_rt_status talos_rt_v1_sampled_property_register(talos_rt_context *context,
                                                      uint64_t class_id,
                                                      uint64_t offset,
                                                      uint64_t size);

// Sorted (key, low, width) triples of 64-bit words. For string keys
// the first word gives the byte count and the bytes follow the triple,
// padded to whole words. Flag 1 denotes four states, flag 2 string keys.
uint64_t talos_rt_v1_element_watch_group(talos_rt_context *context,
                                         uint64_t signal, const void *table,
                                         uint64_t size, uint32_t flags);

talos_rt_status talos_rt_v1_string_scan_source_packed(
    talos_rt_gc_lane_v1 *lane, const void *value, const void *unknown,
    uint64_t bit_width, talos_rt_string_v1 *out_string);
talos_rt_status talos_rt_v1_string_scan_source_container(
    talos_rt_gc_lane_v1 *lane, talos_rt_object_v1 *container,
    talos_rt_string_v1 *out_string);

talos_rt_status talos_rt_v1_random_reserve_source(talos_rt_context *context,
                                                   uint64_t source);
talos_rt_status talos_rt_v1_random_source_enter(talos_rt_context *context,
                                                 uint64_t source,
                                                 uint64_t *out_activation);
talos_rt_status talos_rt_v1_random_source_leave(talos_rt_context *context,
                                                 uint64_t activation);
talos_rt_status talos_rt_v1_random_source_next(talos_rt_context *context,
                                               uint64_t source,
                                               uint64_t *out_value);
talos_rt_status talos_rt_v1_random_source_bounded(talos_rt_context *context,
                                                  uint64_t source,
                                                  uint64_t bound,
                                                  uint64_t *out_value);
talos_rt_status talos_rt_v1_random_source_seed(talos_rt_context *context,
                                               uint64_t source, uint64_t seed);
talos_rt_status talos_rt_v1_random_actor_next(talos_rt_context *context,
                                              uint32_t actor_slot,
                                              uint64_t *out_value);
talos_rt_status talos_rt_v1_random_actor_bounded(talos_rt_context *context,
                                                 uint32_t actor_slot,
                                                 uint64_t bound,
                                                 uint64_t *out_value);
talos_rt_status talos_rt_v1_random_actor_seed(talos_rt_context *context,
                                              uint32_t actor_slot,
                                              uint64_t seed);
uint32_t talos_rt_v1_random_actor_enter(talos_rt_context *context,
                                        uint32_t actor_slot);
void talos_rt_v1_random_actor_leave(talos_rt_context *context,
                                    uint32_t previous);

// A read has a number for warning once and a location for display (7.8.6).
// A quiet read still uses talos_rt_v1_assoc_read_quiet.
talos_rt_status talos_rt_v1_assoc_read_at(talos_rt_object_v1 *array,
                                          const talos_rt_assoc_key_v1 *key,
                                          void *out_value, uint64_t value_size,
                                          void *out_unknown,
                                          uint64_t unknown_size,
                                          const char *location, uint32_t site);

// Reads an entry or the array's own default and tells whether it had either
// (IEEE 1800-2023 7.9.11). The number warns once and the location is displayed
// (7.8.6). A null location makes the read quiet.
talos_rt_status talos_rt_v1_assoc_try_read(talos_rt_object_v1 *array,
                                           const talos_rt_assoc_key_v1 *key,
                                           void *out_value, uint64_t value_size,
                                           void *out_unknown,
                                           uint64_t unknown_size,
                                           uint32_t *out_present,
                                           const char *location, uint32_t site);

talos_rt_status talos_rt_v1_array_unique_key(
    talos_rt_gc_lane_v1 *lane, const uint8_t *value, const uint8_t *unknown,
    uint64_t value_size, const uint8_t *plan, uint64_t plan_size,
    talos_rt_string_v1 *out_key, uint32_t *out_matchable);

// Generated adapters for fixed-width integral signatures. The adapter
// keeps the descriptor ABI when an embedding client replaces the C binding.
typedef talos_rt_status (*talos_rt_word_import_adapter)(
    talos_rt_context *, talos_rt_import_callback_v1, void *, uint64_t *);
talos_rt_status talos_rt_v1_import_call_words(
    talos_rt_context *context, uint32_t importID, uint64_t signature,
    talos_rt_word_import_adapter adapter, uint64_t *words);

// Generated process spawns are already bound to a validated context. Reuse
// its immutable design-bytecode image while retaining the public standalone
// creation entry point for descriptors without a context.
talos_rt_status talos_rt_v1_process_instance_create_for_context(
    talos_rt_context *context, const talos_rt_process_descriptor_v1 *descriptor,
    talos_rt_process_instance_v1 **outInstance);

// Generated startup supplies the checksum and layout the compiler validated.
// Read-only native plane bootstrap is a separate opt-in.
talos_rt_status talos_rt_v1_context_create_embedded_design(
    const talos_rt_execution_descriptor_v1 *execution,
    talos_rt_context **outContext, uint64_t validatedChecksum,
    uint64_t validatedBits, uint32_t bindsNativeReadPlanes);

// Only the generated closed executable's zero-initialized private planes.
talos_rt_status talos_rt_v1_native_state_initialize_bss(
    talos_rt_context *context, uint8_t *value, uint8_t *unknown,
    uint64_t bitCount, const talos_rt_native_state_fill_v1 *fills,
    uint64_t fillCount);

// A generated eval activation's GC lane, entered at its first use: returns
// `*lane` when set, else enters managed execution, records the lane and
// whether this entered it, and returns it (null on failure). The release
// leaves what the acquire entered.
talos_rt_gc_lane_v1 *talos_rt_v1_gc_eval_lane_acquire(talos_rt_context *context,
                                                      talos_rt_gc_lane_v1 **lane,
                                                      uint8_t *entered);
void talos_rt_v1_gc_eval_lane_release(talos_rt_gc_lane_v1 *lane,
                                      uint8_t entered);

// The address of the context's termination word: nonzero once the end of the
// simulation was requested. Valid for the lifetime of the context.
uint32_t *talos_rt_v1_scheduler_termination_word(talos_rt_context *context);
uint32_t talos_rt_v1_scheduler_signal_wait_armed(
    const talos_rt_context *context, uint32_t actorSlot, uint32_t continuation);

// Non-FIFO work that can invalidate an equal-value NBA capture.
uint32_t talos_rt_v1_eval_nba_runtime_pending(talos_rt_context *context,
                                              uint32_t state);

void talos_rt_v1_native_frame_store_wide(
    talos_rt_context *context, uint8_t *valuePlane, uint8_t *unknownPlane,
    uint64_t stateBits, uint64_t handle, uint32_t width, uint32_t flags,
    const uint8_t *value, const uint8_t *unknown);

// Generated constant Postponed VCD view table, valid for the model lifetime.
talos_rt_status talos_rt_v1_dump_bind_aliases(talos_rt_context *context,
                                              const uint64_t *rows,
                                              uint64_t count);

// The exclusive clock loop holds the context lock from successful
// preparation through handoff.
uint32_t talos_rt_v1_periodic_handoff_pending(talos_rt_context *context);
uint32_t talos_rt_v1_periodic_quiet(talos_rt_context *context);
uint32_t talos_rt_v1_periodic_quiet_end(talos_rt_context *context);

// Select the prepared clock's forwarding table. An observed alias keeps
// its original source writer and ordinary fanout on that run.
talos_rt_status talos_rt_v2_prepare_read_periodic(
    talos_rt_context *context, const talos_rt_native_schedule_node *nodes,
    uint32_t nodeCount, const talos_rt_native_periodic_clock_v2 *clocks,
    uint32_t clockCount, const talos_rt_native_periodic_alias_v1 *aliases,
    uint32_t aliasCount, uint64_t *nextEdges,
    talos_rt_native_periodic_control_v1 *control, uint32_t *useViews);
talos_rt_status talos_rt_v1_publish_read_clock(talos_rt_context *context,
                                               uint32_t actor, uint32_t state,
                                               uint64_t low, uint64_t oldValue,
                                               uint64_t newValue,
                                               uint32_t staticPublication);

// Compiler-generated immutable, sorted source actor IDs.
uint32_t talos_rt_v1_observed_writer_guard(talos_rt_context *context,
                                           const uint32_t *actors,
                                           uint64_t count);
uint32_t talos_rt_v1_observed_writer_guard_cached(talos_rt_context *context,
                                                  const uint32_t *actors,
                                                  uint64_t count,
                                                  uint64_t *cacheEntry,
                                                  uint64_t *epoch);
// Empty root sets are clean. Every nonempty root is queried even after
// rejection so diagnostic accounting remains exact.
uint32_t talos_rt_v1_static_specialization_guard_roots(
    talos_rt_context *context, const uint32_t *roots, uint64_t count);

// Storage for the bytes of an aggregate value too large for the stack of a
// native activation. It never outlives the activation that allocated it.
void *talos_rt_v1_aggregate_buffer_allocate(uint64_t size);
void talos_rt_v1_aggregate_buffer_release(void *buffer);

#ifdef __cplusplus
} // extern "C"
#endif

#endif // TALOS_RUNTIME_LIB_PRIVATEENTRIES_H
