//===- Passes.td - Talos conversion pass definitions -----*- tablegen -*-===//

#ifndef TALOS_CONVERSION_PASSES_TD
#define TALOS_CONVERSION_PASSES_TD

include "mlir/Pass/PassBase.td"

def TalosSimPrepareInventoryPass
    : Pass<"talos-sim-prepare-inventory", "mlir::ModuleOp"> {
  let summary = "Validate semantic IR and record frontend facts for design lowering";
  let description = [{
    First half of `talos-sim-prepare`. Validates the elaborated `talos.sv`
    design, synthesizes implicit checker, matched-tracker, and delayed-driver
    semantics, and attaches the frontend facts that `talos-sim-prepare-design`
    needs directly onto the semantic operations.
  }];
  let options = [
    Option<"pruneUnusedCoverage", "prune-unused-coverage", "bool", "true",
           "Delete unreferenced embedded covergroups and their handles">,
    Option<"preserveVPIMethodBindings", "preserve-vpi-method-bindings", "bool", "true",
           "Treat static subroutine variables as observable through VPI">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimPrepareDesignPass
    : Pass<"talos-sim-prepare-design", "mlir::ModuleOp"> {
  let summary = "Lower prepared semantic IR into isolated simulation units";
  let description = [{
    Second half of `talos-sim-prepare`. Flattens design objects into numeric
    descriptors and creates isolated `simulation.func` shells with explicit
    captures.
  }];
  let options = [
    Option<"optimizePartialOutputs", "optimize-partial-outputs", "bool", "true",
           "Use local copies for outputs written in loops or across padding">,
    Option<"optimizeInputNets", "optimize-input-nets", "bool", "false",
           "Use value storage for private single-driver input wires">,
    Option<"preserveVPIMethodBindings", "preserve-vpi-method-bindings", "bool", "true",
           "Retain class method bindings for VPI reflection">,
    Option<"preserveVPIBoxBindings", "preserve-vpi-box-bindings", "bool", "true",
           "Retain untyped mailbox value type bindings for VPI reflection">,
    Option<"enableVPITimingWrites", "enable-vpi-timing-writes", "bool", "false",
           "Read eligible timing limits at event evaluation">,
    Option<"preserveVPIFrames", "preserve-vpi-frames", "bool", "false",
           "Preserve procedural frame activations and statement checkpoints">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimMaterializeDPIExportsPass
    : Pass<"talos-sim-materialize-dpi-exports", "mlir::ModuleOp"> {
  let summary = "Materialize scope-specific DPI function and task export bridges";
  let description = [{
    Builds a capture-free bridge for each elaborated function or task export.
    Bridges resolve scope-specific descriptor captures from the runtime
    context. Function bridges use direct calls; task bridges retain scheduler
    continuations for native and bytecode dispatch.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
}

def TalosSimPrepareSAIFPass
    : Pass<"talos-sim-prepare-saif", "mlir::ModuleOp"> {
  let summary = "Bind forward SAIF directives and mark activity observations";
  let description = [{
    Resolves forward SAIF instance mappings and library conditions against the
    elaborated design (IEEE 1801-2018 Annex I) and records the signals to
    observe during simulation.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect", "talos::saif::SAIFDialect"
  ];
}

def TalosSimPrepareCoveragePass
    : Pass<"talos-sim-prepare-coverage", "mlir::ModuleOp"> {
  let summary = "Collect coverage points and emit the coverage schema";
  let description = [{
    Runs after early symbol DCE and before per-unit lowering so coverage
    identifiers do not depend on the optimization level. Builds the coverage
    schema directly from the IR using the module's coverage policy attributes.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
}

def TalosSimPrepareUnitLoweringPass
    : Pass<"talos-sim-prepare-unit-lowering", "mlir::ModuleOp"> {
  let summary = "Cache symbol tables and callable metadata before parallel unit lowering";
  let description = [{
    Builds read-only symbol tables and callable metadata at the module anchor
    so `talos-sim-lower-unit` workers can lower functions in parallel without
    mutating shared symbol tables.
  }];
}

def TalosSimLowerUnitPass
    : Pass<"talos-sim-lower-unit", "talos::sim::SimFuncOp"> {
  let summary = "Lower one prepared simulation code unit to SSA and CF";
  let description = [{
    Requires `talos-sim-prepare-unit-lowering` on the enclosing module. Workers
    resolve external symbols through the cached parent analysis without reading
    sibling function attributes. Follow with `talos-sim-merge-unit-outlines` on
    `simulation.design` to insert any outlined functions and declarations.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect",
    "mlir::math::MathDialect"
  ];
}

def TalosSimMergeUnitOutlinesPass
    : Pass<"talos-sim-merge-unit-outlines", "talos::sim::SimDesignOp"> {
  let summary = "Insert worker-owned outlines around their original code units";
  let description = [{
    Collects helper functions and declarations produced by parallel
    `talos-sim-lower-unit` workers and inserts them into `simulation.design` in
    source order.
  }];
}

def TalosSimMaterializeSampledCallsPass
    : Pass<"talos-sim-materialize-sampled-calls",
           "talos::sim::SimDesignOp"> {
  let summary = "Give functions the sampled values that $past needs";
  let description = [{
    A function that a sampled value function other than $sampled calls reads the
    sampled values of the variables, nets and properties outside of it (IEEE
    1800-2023 16.5.1, 16.9.3). Each marked call gets a copy of the function that
    reads the values from the Preponed region, from the declarations, or from
    arguments that hold the values at an earlier tick. Reads of declared values
    are resolved here as well. The initial value of a variable is kept only if
    something reads it.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimMaterializeClockedSamplesPass
    : Pass<"talos-sim-materialize-clocked-samples",
           "talos::sim::SimDesignOp"> {
  let summary = "Materialize deferred assertion and coverage clock samplers";
  let description = [{
    Creates the sampling processes and ring storage needed by clocked sampled
    value functions, deferred assertions, and clocked covergroups.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimMaterializeTriggeredStatesPass
    : Pass<"talos-sim-materialize-triggered-states",
           "talos::sim::SimDesignOp"> {
  let summary = "Keep the triggered state of a named event in a bit";
  let description = [{
    A continuous assignment or port connection that reads both the triggered
    state of a named event and a signal gets the state from a hidden bit
    (IEEE 1800-2023 10.3, 15.5.3). One process follows the events and their
    bindings. An array selection reads the corresponding bit with the original
    index. A blocking trigger also updates the bits. Readers that only need to
    wake on events or during setup can keep their direct waits.

    A block with an inferred wait reads the state itself and runs again when
    the state begins. A blocking trigger that begins it also counts in a hidden
    variable, and the block waits for the variable. A trigger or a block can
    name the event through a handle or a part of a variable. Where the event is
    not known at compile time, the trigger compares it with those that the
    blocks read. If a nonblocking or delayed trigger can fire the event, the
    block waits for the event itself.
  }];
  let options = [
    Option<"closedEvents", "closed-events", "bool", "false",
           "Only event triggers in the design can fire a named event">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimThreadProcessCFGPass
    : Pass<"talos-sim-thread-process-cfg", "talos::sim::SimFuncOp"> {
  let summary = "Make process state explicit on every CFG edge";
  let description = [{
    Threads non-capture SSA values that cross a suspension through block
    arguments to make process continuation state explicit. Values defined
    earlier in the same activation keep their SSA definitions. Constant
    continuation operands and design views of process arguments are
    rematerialized instead of being stored in the canonical process frame.

    The pass checks its result and fails in two cases: when a branch passes a
    value to a block argument that differs from the value being restored (or an
    equal pure expression), or when a top-level operation uses an operand that
    its activation neither defines nor restores. The check ignores operations in
    nested regions, operands produced by a terminator, and values carried from
    an earlier loop iteration.
  }];
  let options = [
    Option<"checkOnly", "check-only", "bool", "false",
           "Change nothing and only check that each activation defines or "
           "restores the values that it uses">,
    Option<"singleValuedArguments", "single-valued-arguments", "bool", "false",
           "Take each block argument as one that restores the first value that "
           "a branch passes to it, for tests of the check">
  ];
}

def ShareNativeScopedTemporariesPass
    : Pass<"talos-native-share-scoped-temporaries",
           "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Share stack slots between lifetime-scoped temporaries";
  let description = [{
    Delimits fully initialized stack buffers consumed synchronously by direct
    output in one block, including values nested in argument arrays. Escaping,
    partially initialized and CFG-carried objects retain their lifetimes.
    Gives allocas whose every use lies between one llvm.intr.lifetime.start
    and lifetime.end in a single block a shared entry-block slot per element
    type and alignment. Generated runtime-call buffers would otherwise each
    own a frame slot. Presplit coroutines keep their allocations.
  }];
}

def TalosSimThreadRuntimeStatusesPass
    : Pass<"talos-sim-thread-runtime-statuses", "mlir::ModuleOp"> {
  let summary = "Thread runtime failures through simulation calls";
  let description = [{
    Computes the transitive set of simulation functions that may fail, appends
    a runtime status result to their signatures and call sites, and lowers
    status checks to explicit success and failure control flow.
  }];
}

def TalosSimPlanNativePartitionsPass
    : Pass<"talos-sim-plan-native-partitions",
           "talos::sim::SimDesignOp"> {
  let summary = "Plan native compilation partitions";
  let description = [{
    Groups simulation functions by class or code-unit ownership while keeping
    direct-call SCCs together, and records partition members, imports, exports,
    and dependencies. Partition identities depend only on design structure so
    the manifest can drive parallel object emission, ThinLTO, and caching.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
}

def TalosSimInstrumentManagedRootsPass
    : Pass<"talos-sim-instrument-managed-roots",
           "talos::sim::SimFuncOp"> {
  let summary = "Bind live managed SSA values to precise GC roots";
  let description = [{
    Uses MLIR liveness to allocate and maintain precise managed-root slots
    around collection points and process activation boundaries. By default
    every allocation and call is a collection point. Under polled collection
    (`talos-sim-insert-gc-polls`) only `simulation.gc.safepoint` polls and
    calls not marked `simulation.gc_poll_free` are, and a function without
    one registers no roots.
  }];
  let options = [
    Option<"polled", "polled", "bool", "false",
           "Collect only at GC polls and calls that may reach one">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect", "mlir::LLVM::LLVMDialect",
    "talos::native::NativeDialect"
  ];
}

def TalosSimInstrumentReferenceLifetimesPass
    : Pass<"talos-sim-instrument-reference-lifetimes",
           "talos::sim::SimFuncOp"> {
  let summary = "Release automatic simulation references on CFG exits";
  let description = [{
    Uses MLIR dominance and liveness to insert one owner release on every
    control-flow edge where an automatic simulation reference dies.
  }];
  let options = [
    Option<"bytecodeLocal", "bytecode-local", "bool", /*default=*/"false",
           "Release only private local storage, which native lowering keeps "
           "on its stack and bytecode on the heap; the releases, their edge "
           "blocks and the allocations are marked bytecode-only">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimEraseBytecodeOwnerReleasesPass
    : Pass<"talos-sim-erase-bytecode-owner-releases",
           "talos::sim::SimFuncOp"> {
  let summary = "Erase the owner releases only bytecode needs";
  let description = [{
    Native lowering keeps private local storage on the stack (IEEE 1800-2023
    6.21), so owner releases inserted for the bytecode heap are removed after
    bytecode encoding and their edge blocks are folded back.
  }];
}

def TalosSimMaterializeVPIClassDispatchPass
    : Pass<"talos-sim-materialize-vpi-class-dispatch",
           "talos::sim::SimDesignOp"> {
  let summary = "Record VPI class call dispatch contracts before devirtualization";
  let description = [{
    Materializes explicit `simulation.vpi_class_call_dispatch` declarations for
    virtual calls carrying VPI call-site metadata so later devirtualization or
    inlining preserves source class-method dispatch contracts.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimPruneUnusedInitializationBindingsPass
    : Pass<"talos-sim-prune-unused-initialization-bindings",
           "talos::sim::SimDesignOp"> {
  let summary = "Remove random initialization bindings when unused by the design";
  let description = [{
    Removes `simulation.random.initialization_enter` and
    `simulation.random.initialization_leave` scopes in closed designs that
    neither observe random streams nor depend on logical process identity.
  }];
}

def TalosSimInstrumentVPIFramesPass
    : Pass<"talos-sim-instrument-vpi-frames", "talos::sim::SimDesignOp"> {
  let summary = "Bind source call sites to procedural VPI frame handoffs";
  let description = [{
    Records procedural call sites and frame enter/exit hooks needed by VPI frame
    navigation (IEEE 1800-2023 37.43).
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def TalosSimFinalizePass
    : Pass<"talos-sim-finalize", "mlir::ModuleOp"> {
  let summary = "Remove semantic IR and verify the simulation boundary";
  let description = [{
    Erases remaining `talos.sv` semantic operations after lowering and checks
    that the simulation design is self-contained for optimization and code
    generation.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::math::MathDialect"
  ];
}

def ConvertTalosSimValuesToStandardPass
    : Pass<"convert-talos-sim-values-to-standard", "mlir::ModuleOp"> {
  let summary = "Lower pure four-state packed values to standard integer IR";
  let description = [{
    Converts each !simulation.logic<W> value to an iW value plane and an iW
    unknown plane, lowers the complete pure packed-value operation family, and
    converts standard function and control-flow boundaries. Runtime resources,
    scheduling, time, and simulation code-unit structure are left untouched.
  }];
  let dependentDialects = [
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect",
    "mlir::math::MathDialect",
    "mlir::LLVM::LLVMDialect",
    "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}

def TalosSimLowerRealConversionsPass
    : Pass<"talos-sim-lower-real-conversions",
           "talos::sim::SimFuncOp"> {
  let summary = "Normalize pure simulation real conversions to arith";
  let description = [{
    Rewrites simulation time-to-real and integer/real conversions whose
    operands and results already have standard types. The pass introduces no
    runtime calls. Time-valued operations are normalized later with their
    backend type boundary.
  }];
  let dependentDialects = [
    "mlir::arith::ArithDialect",
    "mlir::math::MathDialect"
  ];
}

def ConvertTalosSimToRuntimePass
    : Pass<"convert-talos-sim-to-runtime", "mlir::ModuleOp"> {
  let summary = "Lower simulation display and file I/O to runtime calls";
  let description = [{
    Lowers literal bytes, display/write formatting, and file I/O operations to
    runtime calls, splitting four-state packed arguments into value and unknown
    planes while leaving context projections and status threading for native
    lowering.
  }];
  let dependentDialects = [
    "talos::runtime::TalosRuntimeDialect",
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::func::FuncDialect",
    "mlir::LLVM::LLVMDialect"
  ];
}

def EncodeTalosSimToBytecodePass
    : Pass<"encode-talos-sim-to-bytecode", "mlir::ModuleOp"> {
  let summary = "Encode the simulation design into embedded bytecode";
  let description = [{
    Serializes the design into a pointer-free bytecode image while leaving
    `simulation.func` operations intact for native lowering. Fails with a
    diagnostic on any unsupported operation. Emits optional VPI and waveform
    reflection data as a separate design database image.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"vpi", "vpi", "std::string", "\"auto\"",
           "Reflection profile: auto, off, read, or full">,
    Option<"requireBytecode", "require-bytecode", "bool", "false",
           "Require scheduler execution through the embedded bytecode tier">,
    Option<"pruneNative", "prune-native", "bool", "false",
           "Omit native actors without interpreter fallbacks">
  ];
}

def PrepareRuntimeToLLVMPass
    : Pass<"prepare-runtime-to-llvm", "mlir::ModuleOp"> {
  let summary = "Prepare runtime ownership, embedded design, and LLVM byte globals";
  let description = [{
    Validates a little-endian 32-bit or 64-bit target layout and runtime buffer
    ownership, materializes embedded design descriptors, and reserves
    byte-global symbols. Leaves runtime operations intact for inspection before
    `convert-runtime-to-llvm`.
  }];
  let dependentDialects = [
    "talos::runtime::TalosRuntimeDialect",
    "mlir::LLVM::LLVMDialect"
  ];
}

def ConvertRuntimeToLLVMPass
    : Pass<"convert-runtime-to-llvm", "mlir::ModuleOp"> {
  let summary = "Convert prepared runtime operations and types to the LLVM C ABI";
  let description = [{
    Converts runtime operations and function/CFG boundary types to LLVM IR,
    emitting external C declarations and out-parameter storage. Requires
    `prepare-runtime-to-llvm`; use the `convert-talos-runtime-to-llvm` pipeline
    to run both together.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                          "talos::schedule::ScheduleDialect",
                          "talos::native::NativeDialect"];
}

def MaterializeRuntimeByteGlobalsPass
    : Pass<"materialize-runtime-byte-globals", "mlir::ModuleOp"> {
  let summary = "Emit read-only byte globals remaining after reachability";
  let description = [{
    Defines LLVM constant byte arrays for embedded design, bytecode, schema,
    and reflection blobs still referenced after symbol pruning.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                          "talos::schedule::ScheduleDialect"];
}

def MaterializeTalosNativeEvalGroupsPass
    : Pass<"talos-materialize-native-eval-groups", "mlir::ModuleOp"> {
  let summary = "Materialize native activation group bodies and boundary state";
  let description = [{
    Expands planned evaluator calls in LLVM dialect after two-state routes are
    specialized and bytecode is encoded, preserving activation predicates and
    publishing state at retained boundaries. Run before computing the final
    native partition manifest; `materialize-native-eval-group-bodies` runs the
    same materializer inside finalization.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def FoldNativeScalarValuesPass
    : Pass<"fold-native-scalar-values", "talos::sim::SimFuncOp"> {
  let summary = "Fold SSA values proved constant by scoped scalar evolution";
  let description = [{
    Uses scoped scalar evolution to replace loop- and branch-determined scalar
    SSA values with constants before native lowering.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                          "mlir::arith::ArithDialect"];
}

def CleanupNativeFunctionPass
    : Pass<"talos-native-cleanup-function", "mlir::func::FuncOp"> {
  let summary = "Canonicalize a lowered native function before LLVM conversion";
  let description = [{
    Packed lowering materializes each constant at its use and leaves foldable
    casts, shifts and repeated address computations; on large designs about
    half of its operations fold away. Canonicalizes and CSEs each lowered
    function where that IR is produced, so LLVM conversion and the module-wide
    native finalization steps work on the reduced IR. Runs only in optimized
    modules (`native.optimization_level` above zero), like the final LLVM
    cleanup. None of these functions suspends: suspending processes are
    already llvm.func coroutine ramps with planned frames. Identical blocks are
    not merged, so lifetime markers keep naming their allocation.
  }];
}

def PrepareNativeLLVMFunctionsPass
    : Pass<"prepare-native-llvm-functions", "mlir::ModuleOp"> {
  let summary = "Publish native LLVM function ABIs and shared runtime symbols";
  let description = [{
    Requires `materialize-native-processes`. Emits shared globals and runtime
    declarations, replaces each `func.func` with an LLVM function shell, and
    caches ABI and symbol tables for parallel `llvm.func` body conversion.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::native::NativeDialect"];
}

def ConvertNativeFunctionBodyPass
    : Pass<"convert-native-function-body-to-llvm", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Convert one prepared native function body to LLVM";
  let description = [{
    Runs nested under `llvm.func` after `prepare-native-llvm-functions`. Each
    worker converts only its own function using the shared ABI and symbol index
    so MLIR can process functions in parallel.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::math::MathDialect",
                           "talos::native::NativeDialect"];
}

def MaterializeNativeGroupPromotionReadinessPass
    : Pass<"materialize-native-group-promotion-readiness", "mlir::ModuleOp"> {
  let summary = "Materialize known-state queries for planned native groups";
  let description = [{
    Builds readiness checks from the domain records on the group latch array so
    a native group can test whether its member roots are two-state known without
    changing owner proofs.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def MaterializeNativePromotionRangeIndexPass
    : Pass<"materialize-native-promotion-range-index", "mlir::ModuleOp"> {
  let summary = "Materialize reverse dependency tables for native two-state proofs";
  let description = [{
    Consumes kernel, group, route, and NBA proof dependencies after native
    specialization and emits the invalidation/recheck hooks and interval tables
    used when an unknown bit is written. Large tables add compact buckets for
    narrow queries while wide queries keep interval lookup.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::native::NativeDialect"];
  let options = [Option<"bucketMinEntries", "bucket-min-entries", "uint64_t",
                        "4096", "Minimum dependency count for compact buckets">];
}

def AddressNativeStateThroughBasesPass
    : Pass<"address-native-state-through-bases", "mlir::ModuleOp"> {
  let summary = "Address native state planes through one base per function";
  let description = [{
    Loads each native state plane's address once from a private constant base
    global the optimizer cannot fold. Accesses remain GEPs from that base, so
    code generation shares materialized offsets across blocks. When both
    planes are used, an assumption preserves their separate storage and
    dereferenceability for alias analysis. Functions that access state in only
    one block, and coroutines, keep direct addresses. Run just before
    translation.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::native::NativeDialect"];
}

def FinalizeNativeLLVMPass
    : Pass<"finalize-native-llvm", "mlir::ModuleOp"> {
  let summary = "Finalize native scheduling, proofs and LLVM partition manifests";
  let description = [{
    Runs, in order, the native LLVM finalization stages:
    finalize-native-llvm-wrappers, materialize-native-eval-routes,
    publish-native-proofs, materialize-native-eval-group-bodies,
    lower-native-ready-words, lower-native-mask-words,
    materialize-native-eval-transactions and finalize-native-functions. Each
    stage expects the output of the previous one.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def FinalizeNativeLLVMWrappersPass
    : Pass<"finalize-native-llvm-wrappers", "mlir::ModuleOp"> {
  let summary = "Convert the module-level wrappers left after body conversion";
  let description = [{
    First native LLVM finalization stage, after
    convert-native-function-body-to-llvm; requires the module's target data
    layout. Converts only the module children that still hold operations that
    are not yet legal (LLVM IR, readiness actions, byte addresses and
    conversion casts are), and reconciles the conversion casts of staged
    runtime types.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::native::NativeDialect"];
}

def MaterializeNativeEvalRoutesPass
    : Pass<"materialize-native-eval-routes", "mlir::ModuleOp"> {
  let summary = "Bind eval routes, NBA commit variants and native thunks";
  let description = [{
    Native LLVM finalization stage: binds each generated eval call to its
    selected two- or four-state body, builds the promotion range index,
    clones the two-state NBA commit variants that call sites ask for, and
    materializes observer and DPI export thunks.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def PublishNativeProofsPass
    : Pass<"publish-native-proofs", "mlir::ModuleOp"> {
  let summary = "Publish unknown-plane writes to native proofs and summaries";
  let description = [{
    Native LLVM finalization stage: each function publishes its unknown-plane
    writes to the unknown summary and to the native proofs that depend on
    them, as a nested llvm.func pipeline, then the promotion windows are
    materialized.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def MaterializeNativeEvalGroupBodiesPass
    : Pass<"materialize-native-eval-group-bodies", "mlir::ModuleOp"> {
  let summary = "Materialize activation group bodies and lower schedule actions";
  let description = [{
    Native LLVM finalization stage: materializes ranked group bodies, as
    talos-materialize-native-eval-groups does, then lowers the remaining
    schedule actions and verifies the generated eval call closure before it
    promotes the residual groups' state to SSA, function by function.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def MaterializeNativeEvalTransactionsPass
    : Pass<"materialize-native-eval-transactions", "mlir::ModuleOp"> {
  let summary = "Materialize eval transactions and drop a two-state unknown plane";
  let description = [{
    Native LLVM finalization stage: materializes native eval transactions,
    removes the unknown plane of a two-state build, and caches pure cones.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::schedule::ScheduleDialect",
                           "talos::native::NativeDialect"];
}

def LowerNativeReadyWordsPass
    : Pass<"lower-native-ready-words", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Lower typed ready set word accesses to LLVM memory accesses";
  let description = [{
    Replaces schedule.ready.word.load/store with a whole-word, 8-byte aligned
    LLVM load or store of the ready set's global: its address once per
    function, at the start of the entry block in the order of first use, then
    an i64 GEP by a dynamic word and a byte GEP to a nonzero static word. An
    access's owner and a load's activation entry become the LLVM access's
    tags, as the LLVM form of a group carries them. Fails when the function
    takes a ready set's address with llvm.mlir.addressof: native passes
    before this point see a set's accesses only as ready actions and typed
    words. Runs in the native finalization pipeline right after
    materialize-native-eval-group-bodies, the last pass that reads the typed
    words.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def LowerNativeMaskWordsPass
    : Pass<"lower-native-mask-words", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Lower typed eval mask word accesses to LLVM memory accesses";
  let description = [{
    Replaces schedule.mask.load/store with a whole-word, 8-byte aligned LLVM
    load or store of the mask's global, addressed as lower-native-ready-words
    addresses ready set words: the mask's address once per function, at the
    start of the entry block in the order of first use, then an i64 GEP by a
    dynamic word and a byte GEP to a nonzero static word. An access's owner
    becomes the LLVM access's group-owner tag. A mask's address may also
    escape (the runtime's proof certificates point at its words, and a reset
    may fill it whole), so raw addresses of a mask stay legal. Runs in the
    native finalization pipeline right after lower-native-ready-words:
    materialize-native-eval-group-bodies is the last pass that emits or reads
    the typed words.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def ReuseNativeGCLanePass
    : Pass<"reuse-native-gc-lane", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Fetch the collector lane once per native invocation";
  let description = [{
    Each runtime call leaves the managed scope depth as it found it, so every
    talos_rt_v1_gc_current_lane call of one invocation returns the same lane,
    unless the function suspends (a coroutine keeps values across its
    suspensions), acquires or releases an eval lane, or stores
    @__talos_current_context. In any other function whose fetches all take the
    loaded context global, a fetch replaces the fetches it dominates. Fetches
    no other fetch dominates become one new fetch in their nearest common
    dominator when that block lies on no cycle and one of them post-dominates
    it, so no path gains a call.
    Runs at the end of the native finalization pipeline, before
    finalize-native-functions.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def LowerNativeStateAccessPass
    : Pass<"lower-native-state-access", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Lower typed native state-plane accesses to LLVM memory accesses";
  let description = [{
    Replaces schedule.state.address with llvm.mlir.addressof of its plane,
    schedule.state.window_address with byte GEPs of it by the dynamic and the
    static offset, and schedule.state.load/store with an LLVM load or store of
    the same alignment through that window address. A plane's address and a
    window's address are taken once per block, at their first use; an address
    nothing uses is dropped. The typed accesses' properties served the native
    passes before this point and are dropped. Fails when the function takes a
    plane's address with llvm.mlir.addressof, or loads, stores or computes an
    address through a typed plane pointer: native passes before this point
    see a plane's accesses only as typed operations.

    Also replaces `schedule.nba.acc.address` with `llvm.mlir.addressof` of its
    record, and `schedule.nba.acc.load`/`store` with an LLVM load or store at
    the field's byte offset in the four-state NBA accumulator layout (or, with
    `two-state`, the same layout without its X/Z field). Fails on any other use
    of a record's address, and on an X/Z field access in the two-state layout.
    Replaces `schedule.nba.index.load`/`store` with a whole-word, 8-byte aligned
    LLVM access of the index global, and fails on `llvm.mlir.addressof` of an
    index global. Runs first in `finalize-native-functions`.
  }];
  let options = [
    Option<"twoState", "two-state", "bool", /*default=*/"false",
           "Lower NBA accumulator records in the two-state layout">
  ];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::native::NativeDialect"];
}

def WeightNativeClockedGuardsPass
    : Pass<"weight-native-clocked-guards", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Weight the guards of clocked kernels for block layout";
  let description = [{
    In an `llvm.func` with the `clocked_kernel` eval role, gives each one-sided
    guard `branch_weights` that predict bypassing its arm, so code generation
    lays the arm out of the fall-through path. A two-sided update testing the
    kernel's entry condition gets the direction most one-sided guards of that
    condition take, when they agree clearly. Branches that already carry weights
    keep them.

    The weights are 16:1, below LLVM's predictable-branch threshold on
    purpose: they order blocks without making LLVM treat the branch as
    predictable, which would keep a small guarded update as a branch instead
    of a select. Runs last in finalize-native-functions of optimized modules.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def VerifyNativeWriteFootprintsPass
    : Pass<"verify-native-write-footprints", "mlir::ModuleOp"> {
  let summary = "Check that generated owners store only into their declared "
                "write footprints";
  let description = [{
    With a static actor-root table that carries scope records, checks every
    generated owner the runtime gives a write footprint: an actor whose scope
    record says its rows are complete (its WRITE rows), the schedule's NBA
    commit (the NBA roots), and the schedule's binder and promotion hooks
    (no state). Every typed state-plane store, and every fill or copy into a
    plane address, that the owner's call closure reaches must lie in the
    containers of roots the owner declares written, or in bytes no root
    owns. Owners are found from the tables the runtime reads: the spawn plans
    and the schedule plan. Fails on a store outside the footprint, a plane
    store whose bytes are unbounded, or a plane address handed to generated
    code. Runs in finalize-native-functions before lower-native-state-access.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def FinalizeNativeFunctionsPass
    : Pass<"finalize-native-functions", "mlir::ModuleOp"> {
  let summary = "Finalize native functions and publish partition manifests";
  let description = [{
    Last native LLVM finalization stage: finalizes every function as a nested
    llvm.func pipeline, with constant-branch threading, canonicalization and
    CSE in optimized modules, publishes the partition manifest, drops the
    native compilation options from the module and verifies it.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "talos::native::NativeDialect"];
}

def ConvertPreparedSimProcessesToLLVMCoroutinesPass
    : Pass<"convert-prepared-sim-processes-to-llvm-coroutines",
           "mlir::ModuleOp"> {
  let summary = "Lower simulation processes to switched-resume LLVM coroutines";
  let description = [{
    Builds target-layout process frames, lowers suspension terminators to
    switched-resume LLVM coroutine points, and converts packed values, runtime
    operations, functions, arithmetic, and control flow to LLVM IR.
  }];
  let dependentDialects = [
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect",
    "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect",
    "mlir::scf::SCFDialect",
    "talos::schedule::ScheduleDialect",
    "talos::native::NativeDialect"
  ];
}

def TalosSimExtractPeriodicClocksPass
    : Pass<"talos-sim-extract-periodic-clocks", "talos::sim::SimDesignOp"> {
  let summary = "Normalize clock processes and extract private toggle clocks";
  let description = [{
    Does two rewrites, before suspension threading and the construction of the
    persistent compute graph.

    A process that drives a clock gets the one form that the generated clock
    loop executes. It qualifies by what it does: every branch and delay folds
    to a constant, and from some assignment on it does nothing but alternate
    one bit with fixed times, whether it is written with forever, repeat or
    while, with equal or unequal times, or with other assignments in front.
    These run in a copy of the operations executed up to that point. The copy
    adds at most 128 operations to a process and 4096 to the design; a process
    beyond that stays as it is. Only with --vpi=off the activation of a named
    block, which nothing can observe or disable then, is removed first.

    In any other process that never ends, equal positive constant delays
    become waits on a private periodic clock. All its assignments, including
    the publication of NBAs and the initialization, stay in the process.

    With --vpi=full a client can write a clock at any time (IEEE 1800-2023
    38.34), so the clock processes stay as they are. Histories on a periodic
    clock still become registers, which take every value from the snapshot of
    the time step.
    The histories and the published copies of a variable that the design never
    writes change only after a client writes it: until then the histories
    assign nothing, and the copies need no time step.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"vpi", "vpi", "std::string", "\"off\"",
           "VPI observability mode: off, read, or full">
  ];
}

def TalosSimMaterializeClockedControlPass
    : Pass<"talos-sim-materialize-clocked-control",
           "talos::sim::SimDesignOp"> {
  let summary = "Make singleton initial clock-control and liveness state explicit";
  let description = [{
    Coalesces same-edge waits in a statically spawned initial process into one
    dispatch boundary. Scalar continuation operands and the resume phase live
    in private design storage shared by native evaluation and coroutine fallback.
    Startup side effects remain in the canonical process entry.

    A statically spawned initial process with one signal wait that can finish
    gets a private live bit, set before the wait and cleared where it
    finishes, and its continuation runs only while the bit is set. A native
    eval activation of the continuation before the wait or after the process
    has finished then changes nothing (IEEE 1800-2023 9.2.1). All of this
    state is internal: VPI and waveform dumps do not see it.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimBuildComputeGraphPass
    : Pass<"talos-sim-build-compute-graph", "talos::sim::SimDesignOp"> {
  let summary = "Derive descriptor-range summaries and the event-region compute graph";
  let description = [{
    Propagates descriptor handles through SSA and CFG edges, computes
    interprocedural bit-range mod/ref summaries, assigns continuation, timing,
    and NBA sites, and attaches the event-region compute graph used by later
    scheduling and native lowering passes.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"workers", "workers", "uint32_t", "1",
           "Number of generated static worker lanes">,
    Option<"vpi", "vpi", "std::string", "\"off\"",
           "VPI observability mode: off, read, or full">,
    Option<"pruneEffectFree", "prune-effect-free", "bool", "false",
           "Erase processes that only read and wait before deriving the graph "
           "(VPI off)">
  ];
}

def PrepareSynchronousNativeTasksPass
    : Pass<"prepare-synchronous-native-tasks", "mlir::ModuleOp"> {
  let summary = "Materialize ordinary native bodies for non-suspending tasks";
  let description = [{
    Gives selected class tasks whose call closure contains no timing controls,
    process control, or foreign calls an ordinary native function body after
    bytecode encoding and before native frame preparation. The original task
    activations remain available for fallback execution.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "talos::native::NativeDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def PrepareNativeScheduleInputsPass : Pass<"prepare-native-schedule-inputs", "mlir::ModuleOp"> {
  let summary = "Validate target layout and prepare native schedule inputs";
  let description = [{
    Validates the LLVM data layout and native storage layouts, materializes
    embedded design metadata, builds the native state plane layout, and
    preserves partition manifests on the module before lowering erases
    `simulation.design`. For bytecode-only designs, emits the minimal runtime
    shell and root spawn helper.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def PrepareNativeProcessFramesPass : Pass<"prepare-native-process-frames", "mlir::ModuleOp"> {
  let summary = "Analyze and record native process coroutine frames";
  let description = [{
    Materializes native state planes, scheduler globals, and runtime ABI
    declarations, computes target-layout coroutine frames and table-process
    candidates for each suspending process in parallel, and records the frame
    checkpoints used to verify ABI stability across native passes.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect", "mlir::ub::UBDialect",
    "talos::native::NativeDialect"
  ];
}
def PrepareNativeManagedRootsPass : Pass<"prepare-native-managed-roots", "mlir::ModuleOp"> {
  let summary = "Materialize native NBA accumulators, clock plans, and GC roots";
  let description = [{
    Prepares synchronous native task calls, materializes generated NBA
    accumulators and periodic clock plans, computes schedule ranks and
    unmanaged-process marks, and instruments live managed values as GC roots
    across process suspensions.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def PrepareNativeFragmentsPass : Pass<"prepare-native-fragments", "mlir::ModuleOp"> {
  let summary = "Lower packed types and materialize direct activation fragments";
  let description = [{
    Erases unused observer bindings, assigns unknown-summary root indices,
    threads runtime statuses, lowers packed simulation values, and materializes
    direct activation fragments and their four-/two-state route shells.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def PlanNativeExecutableNodesPass : Pass<"schedule-plan-native-executable-nodes", "mlir::ModuleOp"> {
  let summary = "Assign ranked schedule nodes for each process and continuation";
  let description = [{
    Collects the entry and per-continuation schedule ranks, actor slots,
    bytecode fallback continuations, and fusion-group assignments for every
    suspending process.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def MaterializeNativeProcessesPass : Pass<"materialize-native-processes", "mlir::ModuleOp"> {
  let summary = "Materialize native process coroutines, spawn helpers, and eval plan";
  let description = [{
    Emits the generated evaluator plan (falling back to the generic scheduler if
    LLVM-level eligibility checks fail), builds process activation and spawn
    helpers, lowers remaining NBA stages, and converts simulation processes to
    LLVM coroutines.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}

def PlanNativeStatePass : Pass<"schedule-plan-native-state", "mlir::ModuleOp"> {
  let summary = "Plan native state access and NBA root policies";
  let description = [{
    Inspects VPI capabilities, procedural overrides, observers, and power
    updates to classify storage and net roots as direct, guarded, or generic
    and determine whether continuous contribution history must be retained.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def PlanNativeActorsPass : Pass<"schedule-plan-native-actors", "mlir::ModuleOp"> {
  let summary = "Plan native actor slots and AOT eligibility";
  let description = [{
    Computes AOT eligibility, assigns static actor slots, identifies dynamic or
    runtime-checkpoint actors, and determines whether the design qualifies for
    a closed native evaluation island.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def PlanNativeSchedulePass : Pass<"convert-simulation-to-native-schedule", "mlir::ModuleOp"> {
  let summary = "Plan native static fanout, NBA staging, and periodic clocks";
  let description = [{
    Selects static state, fanout, NBA, and control capabilities for the design,
    builds the static fanout and NBA staging plans, and pairs periodic clock
    generators with their schedule plans.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def PlanNativeEvalOwnershipPass : Pass<"schedule-plan-native-eval-ownership", "mlir::ModuleOp"> {
  let summary = "Assign evaluator ownership across direct fragments and groups";
  let description = [{
    Maps direct activation fragments and fused bodies to evaluator owners,
    identifies convergence groups and runtime-checkpoint boundaries, and checks
    whether the generated evaluator covers every required fanout target.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def ResolveNativeEvalSchedulePass : Pass<"schedule-resolve-native-eval", "mlir::ModuleOp"> {
  let summary = "Resolve the ranked native evaluator schedule and transactions";
  let description = [{
    Orders executable schedule nodes, resolves the ranked native evaluator plan
    and ready-set transitions, verifies deferred owner ordering, and promotes
    single-pass or forward-only convergence owners out of iterative
    re-evaluation.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect",
    "talos::native::NativeDialect"
  ];
}
def AdmitNativeStartedOwnersPass : Pass<"schedule-admit-native-started-owners", "mlir::ModuleOp"> {
  let summary = "Create single-wait eval owners already waiting at their continuation";
  let description = [{
    Runs after `schedule-resolve-native-eval`. Marks each eval owner that has a
    pure entry and waits at one signal event control for its whole life using
    `schedule.native.started_at` (and `schedule.native.time_zero_activation`
    for an `always_comb`-shaped owner in a static eval island). Its spawn then
    creates it already waiting there (IEEE 1800-2023 4.7, 9.2.2.2).
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect", "mlir::LLVM::LLVMDialect",
    "talos::native::NativeDialect"
  ];
}

def ConvertNativeScheduleActionsToLLVMPass
    : Pass<"convert-native-schedule-actions-to-llvm", "mlir::ModuleOp"> {
  let summary =
      "Expand native scheduling actions into LLVM memory and runtime operations";
  let description = [{
    Lowers `schedule` ready-set, NBA-batch, and dispatch actions into LLVM IR
    while preserving ready-set update order and publication boundaries
    (IEEE 1800-2023 4.3, 4.5--4.7).
  }];
  let dependentDialects = ["talos::schedule::ScheduleDialect",
                           "mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "talos::native::NativeDialect"];
  let options = [Option<
      "coalesce", "coalesce", "bool", "true",
      "Combine unobservable pending-set updates before expansion">];
}
def LowerNativeWordRegionsPass
    : Pass<"convert-schedule-word-regions", "mlir::ModuleOp"> {
  let summary = "Inline schedule word regions into their enclosing CFG";
  let description = [{
    Splices each `schedule.word.region` body into its enclosing function CFG and
    replaces `schedule.word.yield` with branches to the following block.
  }];
  let dependentDialects = ["mlir::cf::ControlFlowDialect"];
}

def RankNativeProcessesPass
    : Pass<"schedule-rank-native-processes", "mlir::ModuleOp"> {
  let summary = "Plan and materialize native processes using the selected rank analysis";
  let description = [{
    Runs native process planning and materialization using either heuristic
    dependency ranking or bounded Z3 ranking, accepting a reordered plan only
    when it preserves the emitted layout certificates.
  }];
  let options = [
    Option<"strategy", "native-rank", "talos::analysis::NativeRankStrategy",
           "talos::analysis::NativeRankStrategy::Heuristic",
           "Native evaluator rank analysis",
           [{llvm::cl::values(
               clEnumValN(talos::analysis::NativeRankStrategy::Heuristic,
                          "heuristic", "Dependency traversal"),
               clEnumValN(talos::analysis::NativeRankStrategy::Z3, "z3",
                          "Constrained native evaluator ranking"))}]>,
    Option<"nativeWords", "native-words", "bool", "true",
           "Optimize independent native word lanes">,
    Option<"nativeAggregates", "native-aggregates", "bool", "true",
           "Forward proved native SSA array elements">
  ];
}

def ThreadNativeProcessCFGPass
    : Pass<"thread-native-process-cfg", "talos::sim::SimFuncOp"> {
  let summary = "Thread suspension-live values through one process CFG";
  let description = [{
    Rewrites a suspending `simulation.func` so SSA values live across
    suspensions pass through explicit CFG block arguments before frame
    planning.
  }];
}

def PrepareNativeFunctionFramePass
    : Pass<"prepare-native-function-frame", "talos::sim::SimFuncOp"> {
  let summary = "Compute and annotate the native coroutine frame of one function";
  let description = [{
    Runs native process frame analysis on one `simulation.func` and attaches
    continuation IDs and wait offsets to its suspending operations.
  }];
  let dependentDialects = ["talos::schedule::ScheduleDialect"];
}

def PublishNativeFunctionFramePass
    : Pass<"publish-native-function-frame", "talos::sim::SimFuncOp"> {
  let summary = "Publish one prepared native function frame to pipeline state";
  let description = [{
    Moves the cached per-function frame and continuation table into the parent
    module's native pipeline analysis slot without modifying IR.
  }];
}

def PromoteNativeGroupFunctionPass
    : Pass<"promote-native-group-function", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Promote group state planes in one lowered native LLVM function";
  let description = [{
    Promotes value and unknown state-plane windows to SSA inside one residual
    LLVM function using cached group-promotion inputs from the enclosing module.
  }];
  let dependentDialects = [
    "mlir::LLVM::LLVMDialect",
    "talos::schedule::ScheduleDialect",
    "talos::native::NativeDialect"
  ];
}

def PublishNativeUnknownSummaryPass
    : Pass<"publish-native-unknown-summary", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Instrument unknown-plane writes to update root unknown summaries";
  let description = [{
    Instruments stores, copies, and escapes of unknown state-plane memory in
    one LLVM function so root unknown summary bits stay sound for guarded
    two-state checks.
  }];
  let dependentDialects = [
    "mlir::LLVM::LLVMDialect",
    "talos::schedule::ScheduleDialect",
    "talos::native::NativeDialect"
  ];
}

def NativeFunctionFinalizationPass
    : Pass<"talos-native-finalize-function", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Legalize wide bitwise planes and finalize native function policy";
  let description = [{
    Splits very wide closed bitwise integer planes into 64-bit word vectors,
    scopes and shares output temporaries, removes consumed source-owner
    metadata, and applies native function alignment and inlining policy.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def InventoryNativeFunctionSymbolsPass
    : Pass<"inventory-native-function-symbols", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Collect cross-partition symbol references for one LLVM function";
  let description = [{
    Records cross-partition symbol references of one `llvm.func` into the
    enclosing module's cached partition inventory without modifying IR.
  }];
}

def PublishNativeFunctionProofsPass
    : Pass<"publish-native-function-proofs", "mlir::LLVM::LLVMFuncOp"> {
  let summary = "Emit scoped proof invalidation writes for one LLVM function";
  let description = [{
    Instruments canonical state writes in one `llvm.func` that can invalidate
    cached promotion range proofs and removes consumed write-range metadata.
  }];
  let dependentDialects = [
    "mlir::LLVM::LLVMDialect",
    "talos::schedule::ScheduleDialect",
    "talos::native::NativeDialect"
  ];
}

def AddMinimalNativeMainPass
    : Pass<"add-minimal-native-main", "mlir::ModuleOp"> {
  let summary = "Add a trivial LLVM main function when none is defined";
  let description = [{
    Appends an `llvm.func @main() -> i32` returning zero when the module does
    not already define `main`, allowing empty or declaration-only designs to
    link as executables.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def PruneNativeExecutableSymbolsPass
    : Pass<"prune-native-executable-symbols", "mlir::ModuleOp"> {
  let summary = "Eliminate unreachable LLVM symbols in a closed executable module";
  let description = [{
    Marks defined top-level LLVM functions and globals other than `main`, DPI
    exports, and explicitly listed export names private, drops the physical
    partition manifest attribute, and erases unreachable definitions.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
  let options = [
    ListOption<"exports", "exports", "std::string",
               "Additional top-level symbol names to retain">
  ];
}

def BalanceNativeGlobalInitializersPass
    : Pass<"balance-native-global-initializers", "mlir::ModuleOp"> {
  let summary = "Rewrite large flat LLVM array global initializers as balanced trees";
  let description = [{
    Replaces flat `llvm.insertvalue` chains of at least 256 elements in
    internal or private constant `llvm.mlir.global` arrays with balanced trees
    of arrays and structs that preserve ABI layout and alignment.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect"];
}

def LowerNativeStartupLifecyclePass
    : Pass<"lower-native-startup-lifecycle", "mlir::ModuleOp"> {
  let summary = "Lower scheduler startup and VPI lifecycle ops to runtime calls";
  let description = [{
    Expands `schedule.lifecycle.start`, `schedule.lifecycle.finish`, and
    `schedule.lifecycle.shutdown` in `main` into runtime state-plane bindings,
    initial driver resolution, and VPI startup/shutdown calls.
  }];
  let dependentDialects = [
    "mlir::LLVM::LLVMDialect",
    "talos::schedule::ScheduleDialect",
    "talos::native::NativeDialect"
  ];
  let options = [
    ListOption<"startupModules", "startup-modules", "std::string",
               "VPI startup shared-library names in load order">
  ];
}

#endif // TALOS_CONVERSION_PASSES_TD
