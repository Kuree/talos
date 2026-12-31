//===- NativeDialect.td - Native backend metadata ----------*- tablegen -*-===//

#ifndef TALOS_DIALECT_NATIVE_NATIVEDIALECT_TD
#define TALOS_DIALECT_NATIVE_NATIVEDIALECT_TD

include "mlir/IR/DialectBase.td"

def NativeDialect : Dialect {
  let name = "native";
  let cppNamespace = "::talos::native";
  let summary = "facts the native code generator carries between its passes";
  let description = [{
    `native` names the facts that native lowering, scheduling and the driver
    exchange through the IR: compilation options on the module, partition
    inventories for separate object emission, coroutine frame layouts and
    their replay certificates, and per-operation lowering certificates. It
    has no operations; its attributes annotate operations of other dialects
    and are consumed before LLVM translation.
  }];
  let useDefaultAttributePrinterParser = 1;
  let hasOperationAttrVerify = 1;
  let discardableAttrs = (ins
    // Module: compilation options.
    "::mlir::IntegerAttr":$optimization_level,
    "::mlir::IntegerAttr":$max_state_domain_functions,
    // Preserve four-state computation; also applies to bytecode narrowing.
    "::mlir::UnitAttr":$disable_two_state_specialization,
    // Frontend two-state semantics with value-only canonical storage.
    "::mlir::UnitAttr":$two_state,
    // Storage/net descriptor pairs placed together for Preponed sampling.
    "::mlir::DenseI64ArrayAttr":$sampled_placement,
    // Print native planning and timing diagnostics to stderr.
    "::mlir::UnitAttr":$debug_timing,
    // Report every executor, cohort or design-wide mode that leaves the
    // tier-1 path, one structured record per decision (FallbackReport.h).
    "::mlir::UnitAttr":$fallback_report,
    // Tell the user in plain words what keeps the generated clock scheduler
    // off for the whole design.
    "::mlir::UnitAttr":$explain_scheduler,
    // --debug-check-wakeups: the runtime verifies the deliverer of every signal
    // wait at the end of each time slot.
    "::mlir::UnitAttr":$check_wakeups,
    // Module: native processes are materialized as functions, so LLVM
    // function preparation may begin; native LLVM finalization removes it.
    "::mlir::UnitAttr":$processes_materialized,
    // The driver lowers a complete executable and may omit unreferenced
    // implementation helpers. Object and IR emission keep public helpers.
    "::mlir::UnitAttr":$closed_executable,
    // Module: startup steps the driver requests of the generated scheduler
    // main, which places them as schedule.lifecycle operations: synchronize
    // the native state planes with the canonical image, resolve initial
    // driver values, and run the VPI startup and shutdown callbacks.
    "::mlir::UnitAttr":$startup_state_sync,
    "::mlir::UnitAttr":$startup_resolve_initial_drivers,
    "::mlir::UnitAttr":$startup_vpi,
    // Tier 1 must materialize readable source state at callback boundaries.
    "::mlir::UnitAttr":$readable_eval_state,
    // A final native link has no reachable foreign VPI application.
    "::mlir::UnitAttr":$no_vpi_application,

    // On an external llvm.func: the native runtime entry it declares, whose
    // symbol and prototype it must have.
    "::talos::native::RuntimeEntryAttr":$runtime_entry,

    // Stable semantic partition of a function or global, independent of the
    // worker count, so object emission and caches share one boundary.
    "::mlir::StringAttr":$partition,
    // Design: `#native.partition` inventory planned before lowering.
    "::mlir::ArrayAttr":$partition_manifest,
    // Module: `#native.design_partitions`, preserved once designs are erased.
    "::mlir::ArrayAttr":$partition_manifests,
    // Module: `#native.element_default` images the runtime learns before any
    // process runs, preserved once designs are erased.
    "::mlir::ArrayAttr":$element_defaults,
    // Module: `#native.element_reals`, for the same reason.
    "::mlir::ArrayAttr":$element_reals,
    // Module: link-complete `#native.partition` inventory of LLVM symbols and
    // their cross-partition references, which object emission consumes.
    "::mlir::ArrayAttr":$physical_partition_manifest,

    // Coroutine frame a ramp function allocates.
    "::talos::native::FrameAttr":$frame,
    // Immutable canonical-frame certificate of a function, and the module
    // inventory of replayable functions. Valid only at the frames boundary,
    // before derived native specialization.
    "::talos::native::FrameInputsAttr":$frame_inputs,
    "::talos::native::FrameCheckpointAttr":$frame_checkpoint,

    // Lowered function entry.
    "::mlir::IntegerAttr":$entry_kind,
    "::mlir::IntegerAttr":$scratch_size,
    "::mlir::IntegerAttr":$observer_width,
    "::mlir::BoolAttr":$observer_four_state,
    "::mlir::DenseI64ArrayAttr":$spawn_capture_offsets,
    "::mlir::IntegerAttr":$spawn_capture_size,
    // An admitted generated owner spawned as a virtual owner (two-tier P1c,
    // TALOS_RT_SPAWN_VIRTUAL): its descriptor offers only its bytecode body.
    "::mlir::UnitAttr":$virtual_owner,
    "::mlir::IntegerAttr":$initialization_scope,
    "::mlir::DenseI64ArrayAttr":$method_argument_sizes,
    "::mlir::DenseI64ArrayAttr":$method_argument_roots,
    // Virtual call: compiler-generated ordinal and depth in the shared
    // native method table. Recomputed before native conversion.
    "::mlir::DenseI32ArrayAttr":$method_vtable_path,
    // Method/task: ordinary native body proven to return without suspension.
    // The original task keeps its canonical activation and bytecode ABI.
    "::mlir::FlatSymbolRefAttr":$synchronous_task_body,
    // Native call already executed through an ordinary helper. Keep the task
    // terminator as the canonical continuation/ownership transfer boundary.
    "::mlir::UnitAttr":$synchronous_task_call,
    "::mlir::IntegerAttr":$table_wait,
    "::mlir::UnitAttr":$unmanaged,
    "::mlir::UnitAttr":$shared_callback,
    "::mlir::UnitAttr":$runtime_publication_certified,
    "::mlir::UnitAttr":$ranked_signal_writer,
    "::mlir::UnitAttr":$owner_release_instrumented,
    // An owner release only bytecode needs, the edge block branch holding
    // one, or the allocation it releases: private local storage, which
    // native lowering keeps on its invocation's stack.
    "::mlir::UnitAttr":$bytecode_owner_release,

    // Driver lowering certificates.
    "::mlir::IntegerAttr":$driver_id,
    "::mlir::IntegerAttr":$driver_low,
    "::mlir::IntegerAttr":$net_id,
    "::mlir::UnitAttr":$exact_driver_range,
    "::mlir::UnitAttr":$whole_driver,
    // A drive of a `simulation.contribution_mirrors_net` driver, re-proved on
    // the native IR: lowering stores no driver contribution slot.
    "::mlir::UnitAttr":$mirror_contribution,
    "::mlir::UnitAttr":$guarded_bulk_drive,
    "::mlir::UnitAttr":$clean_bulk_drive,

    // State access and managed-root certificates.
    "::mlir::UnitAttr":$bulk_copy_source_assume_clean,
    "::mlir::UnitAttr":$guarded_ref_store,
    // Starts each iteration of a loop that dispatches to one of many cases:
    // the state accesses it dominates address the state planes through bases
    // derived again at this operation.
    "::mlir::UnitAttr":$state_bases_per_iteration,
    // Numeric instance property of an allocation used only by the current
    // activation and its statically bound receiver calls.
    "::mlir::UnitAttr":$private_class_field,
    "::mlir::UnitAttr":$private_queue,
    // Ends the prologue that reacquires an activation's root record at a
    // resume target; coroutine lowering runs it only on scheduler resumption.
    "::mlir::UnitAttr":$managed_root_activation_prologue,
    "::mlir::DenseI64ArrayAttr":$transferred_references,
    "::mlir::DenseI32ArrayAttr":$no_transition_roots,
    // With check_wakeups: the static signals that this function stores without
    // a report, as the plan has no process that waits for them.
    "::mlir::DenseI32ArrayAttr":$unreported_store_roots,

    // Globals generated for runtime tables.
    "::mlir::StringAttr":$string_global,
    "::mlir::StringAttr":$sdf_table_global,
    "::mlir::IntegerAttr":$sdf_table_bytes,
    "::mlir::StringAttr":$scan_prefix_global,
    "::mlir::StringAttr":$file_scan_prefix_global,
    "::mlir::StringAttr":$aggregate_bitstream_plan_global,
    "::mlir::StringAttr":$aggregate_member_table,
    "::mlir::StringAttr":$container_pattern_plan_global,
    "::mlir::IntegerAttr":$container_pattern_plan_size,
    "::mlir::IntegerAttr":$box_type_id,
    "::mlir::IntegerAttr":$vpi_local_id,
    "::mlir::IntegerAttr":$vpi_call_id
  );
}

#endif // TALOS_DIALECT_NATIVE_NATIVEDIALECT_TD
