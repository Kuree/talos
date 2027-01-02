//===- Passes.td - Simulation transformation passes -------*- tablegen -*-===//

#ifndef TALOS_DIALECT_SCHEDULE_TRANSFORMS_PASSES_TD
#define TALOS_DIALECT_SCHEDULE_TRANSFORMS_PASSES_TD

include "mlir/Pass/PassBase.td"

def TalosSimVerifyComputeGraphPass
    : Pass<"talos-sim-verify-compute-graph", "talos::sim::SimDesignOp"> {
  let summary = "Verify fragment ABIs, range summaries, and region schedules";
  let description = [{
    Verifies the compute graph independently of its builder: dense node IDs,
    valid descriptor-range effects and edges, complete event regions, unique
    region membership, fixed site targets, and fragment ABI records. Can also be
    run on reloaded simulation IR.
  }];
  let dependentDialects = [
    "talos::schedule::ScheduleDialect"
  ];
}

def TalosSimMaterializeGraphRegionsPass
    : Pass<"talos-sim-materialize-graph-regions",
           "talos::sim::SimDesignOp"> {
  let summary = "Materialize compute regions as coarse native kernels";
  let description = [{
    Merges adjacent acyclic groups into coarse tasks while keeping fine
    fragment IDs as bytecode, VPI, and fallback boundaries. Convergence and
    control-loop groups stay separate kernels. Assigns whole kernels to worker
    lanes and records physical trigger groups, owner/ready-bit assignments,
    native vs. runtime scheduler ownership, mixed-owner root barriers, and
    two-state promotion closures for native lowering.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect"
  ];
  let options = [
    Option<"maxAcyclicCost", "max-acyclic-cost", "uint64_t", "4096",
           "Maximum static cost of one merged acyclic kernel">
  ];
}

def TalosSimSpecializeStaticStateNBAPass
    : Pass<"talos-sim-specialize-static-state-nba",
           "talos::sim::SimDesignOp"> {
  let summary = "Plan guarded direct static state and fixed-root NBA";
  let description = [{
    Consumes the compute graph and records a specialization plan for fixed
    storage roots. Integer and logic roots within `max-packed-width` receive a
    direct or guarded state policy and actor read/write dependencies. Every
    eligible fixed-storage NBA root receives a commit order independent of the
    direct-state width limit. Does not clone or rewrite process bodies.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect"
  ];
  let options = [
    Option<"maxPackedWidth", "max-packed-width", "uint32_t", "64",
           "Maximum fixed packed integer or logic root width">,
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit remarks for roots and operations left generic">
  ];
}

def TalosSimPlanStaticSuperstepPass
    : Pass<"talos-sim-plan-static-superstep",
           "talos::sim::SimDesignOp"> {
  let summary = "Plan a guarded fixed-actor native AOT superstep";
  let description = [{
    Consumes the single-worker compute graph and records a superstep candidate
    over its fixed actor set. Native lowering combines this candidate with AOT
    eligibility checks and drops it when later ABI or operation checks require a
    hybrid schedule. At run time the plan runs only while VPI state stays clean.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect"
  ];
  let options = [
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit a remark explaining why no static superstep was planned">
  ];
}

def TalosSimFuseComputeFragmentsPass
    : Pass<"talos-sim-fuse-compute-fragments",
           "talos::sim::SimDesignOp"> {
  let summary = "Plan static compute-fragment fusion";
  let description = [{
    Groups single-worker suspension fragments with identical direct sensitivity
    into AOT execution batches. Rejects observable or control-sensitive
    boundaries and records fusion metadata without changing bytecode
    continuation boundaries or the CFG.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect"
  ];
  let options = [
    Option<"bodyFusion", "body-fusion", "bool", "false",
           "Plan candidates for physical process-body fusion instead of AOT dispatch batches">,
    Option<"primitiveOnly", "primitive-only", "bool", "false",
           "Restrict physical body fusion to continuous built-in primitive actors">,
    Option<"maxStraightLineMembers", "max-straight-line-members", "uint32_t", "16",
           "Maximum number of continuous actors in one i64-mask region kernel">
  ];
}

def TalosSimArmEventCombinationalPass
    : Pass<"talos-sim-arm-event-combinational", "talos::sim::SimDesignOp"> {
  let summary = "Reshape `always @(list)` blocks body-first with an armed bit";
  let description = [{
    Gives each root-spawned `always` process whose only wait is one leading
    change-only event control a two-state design bit, set by a one-shot
    initial process at the first event of that control (IEEE 1800-2023
    9.4.2). The block becomes body-first: it runs its body while the bit is
    set and then waits on its list and the bit, so combinational statement
    planning can treat it like always_comb. Only blocks that are the sole
    writer of their targets qualify. Behavior is preserved up to the order of
    the processes one event wakes (4.7); designs that can observe the extra
    process or variable (process identity, random-state capture, waveform
    dumps) are left alone. Skipped without a VPI-off compute graph;
    invalidates the compute graph when it changes the design.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect",
  ];
}

def TalosSimFuseObservedProcessesPass
    : Pass<"talos-sim-fuse-observed-processes", "talos::sim::SimDesignOp"> {
  let summary = "Resume all Observed waiters of one clock edge as one process";
  let description = [{
    Fuses root-spawned processes whose only wait is an edge wait that resumes
    in the Observed region, such as concurrent assertions (IEEE 1800-2023
    4.4.2.5), when they wait for the same edge of the same root. The fused
    process runs every member's start-up code in turn, waits once, and runs
    each member's activation in turn, an order of their Observed events that
    4.7 permits. Members must not depend on their process identity, use
    random state, or write design state. Skipped when the compute graph has
    VPI enabled; invalidates the compute graph when it changes the design.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimFuseClockedKernelsPass
    : Pass<"talos-sim-fuse-clocked-kernels", "talos::sim::SimDesignOp"> {
  let summary = "Run each clock edge's processes as one activation with direct NBA stores";
  let description = [{
    Fuses the root-spawned edge-triggered processes of one clock alias class
    and edge, across instances, into a single activation. Inside it, an NBA
    whose root is written only there, is observed only by side-effect-free
    combinational processes, and is not accessed by any activation that can
    run between the kernel and the NBA region becomes a store at its
    statement. Where a read may follow an NBA site of its root, the kernel
    instead keeps each site's value and target operands and applies them
    after its last member, or the read uses a snapshot of the incoming value.
    Requires VPI off and a single worker; invalidates the compute graph when
    it changes the design.

    With `defer`, the kernel can run last among the Active events of
    its pass (IEEE 1800-2023 4.7). The clocked kernel role and
    `resume_region = inactive` together give it that priority. It and
    the Active events it wakes precede a real `#0` (4.4.2.3, 4.5).
    The direct-store proof covers those wakes, other kernels and later
    events in the phase. The driver enables this by default with
    `--clocked-kernels=deferred`.

    Matching multi-edge controls, including clock-or-asynchronous-reset
    controls, can form deferred kernels. The complete event control and each
    member's reset branch are retained; every watched input must be proved
    unchanged after the kernel in its phase. Different watched roots, edge
    polarities or time-zero behavior remain separate controls.

    Processes that no such kernel runs, wait for the same edges of the same
    bits and only read the design and capture NBAs still become one activation,
    in the Active region and with every NBA queued (IEEE 1800-2023 4.7,
    9.4.2.1, 10.4.2). This needs no proof about the rest of the design, so it
    also holds with force and with DPI calls that access the design.
  }];
  let options = [
    Option<"defer", "defer", "bool", /*default=*/"false",
           "Allow kernels that resume in the Inactive region">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def PlanCombinationalStatementsPass
    : Pass<"schedule-plan-combinational-statements", "talos::sim::SimDesignOp"> {
  let summary = "Plan source-ordered DAGs across combinational process boundaries";
  let description = [{
    Uses whole-design call, storage and statement dependence analysis to find
    artificial process SCCs whose individual operations form a DAG. Plans only
    complete, exclusive, finite combinational activations. The materializer
    rechecks the proof and preserves every process's statement order. Actual
    feedback and unsupported effects retain their existing scheduler.

    Each cohort then grows over the acyclic activations connected to it whose
    writes only combinational processes observe and which do not wake on an
    edge-triggered root, so one wake runs that logic once in data order. A
    rejected grown cohort falls back to the cohorts it contains.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "talos::schedule::ScheduleDialect",
                           "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect"];
  let options = [Option<"maxMembers", "max-members", "unsigned", "0",
                        "Maximum activations in one statement DAG (0: unlimited)">,
                 Option<"explain", "explain", "bool", "false",
                        "Report rejected activation and component proofs">,
                 Option<"growAcyclic", "grow-acyclic", "bool", "true",
                        "Grow each cohort over its connected acyclic activations">,
                 Option<"componentSections", "component-sections", "bool", "false",
                        "Recover convex compilable sections around feedback and execution boundaries">];
}

def TalosSimMaterializeComputeFusionPass
    : Pass<"talos-sim-materialize-compute-fusion",
           "talos::sim::SimDesignOp"> {
  let summary = "Fuse adjacent process activations into one body";
  let description = [{
    Consumes body-fusion metadata and combines root-created processes with the
    same direct sensitivity into one simulation function while preserving
    activation order. Rewrites root spawn captures and invalidates the compute
    graph so it can be rebuilt from the fused CFG.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect", "mlir::ub::UBDialect"
  ];
  let options = [
    Option<"materializeEvalBodies", "materialize-eval-bodies", "bool", "true",
           "Clone native evaluators after the final body-fusion round">,
    Option<"interleaveRearms", "interleave-rearms", "bool", "false",
           "Materialize proven pulse-SCC re-arm interleavings of original processes">,
    Option<"handoffBodies", "handoff-bodies", "bool", "true",
           "Give processes with Active handoffs eval bodies; otherwise the "
           "runtime scheduler runs them and their peers">
  ];
}

def SpecializeReferenceJoinsPass
    : Pass<"schedule-specialize-reference-joins", "talos::sim::SimFuncOp"> {
  let summary = "Specialize small reference joins along their incoming edges";
  let description = [{
    Expose storage identities hidden by CFG block merging. Clone small blocks
    that receive different references, without moving statements or creating
    runtime recovery. The total duplicated work is bounded per function.
  }];
  let options = [Option<"nativeBodiesOnly", "native-bodies-only", "bool",
                        "false", "Only rewrite borrowed native evaluator bodies">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def LowerConditionalReferenceAccessesPass
    : Pass<"schedule-lower-conditional-reference-accesses",
           "talos::sim::SimFuncOp"> {
  let summary = "Lower selected reference accesses to conditional branches";
  let description = [{
    Access the selected reference at the original statement, preserving source
    snapshots and effects between reference selection and use. Pure reference
    views are rebuilt in the selected arm, a plain CFG block that later CFG
    cleanups keep apart from the other arm; an access inside a single-block
    region keeps a structured choice. This removes mixed local and canonical
    reference families from generated native kernels without speculative
    loads or runtime handoff.
  }];
  let options = [Option<"nativeBodiesOnly", "native-bodies-only", "bool",
                        "false", "Only rewrite borrowed native evaluator bodies">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect",
                           "mlir::scf::SCFDialect"];
}

def LocalizePrivateEvalStoragePass
    : Pass<"schedule-localize-private-eval-storage",
           "talos::sim::SimDesignOp"> {
  let summary = "Localize evaluator storage using activation memory proofs";
  let description = [{
    After evaluator cloning and inlining, prove exclusive storage ownership and
    write-before-read coverage within each invocation. Replace eligible roots
    with typed local allocations while retaining canonical coroutine storage.
    Unwatched shared roots with no callee or external observer use local slots
    with incoming-value preservation and one write-back per return. Large
    partially written roots retain their stores and only forward loads.
    Rebuild the compute graph after changing evaluator memory effects.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                          "talos::schedule::ScheduleDialect",
                          "mlir::arith::ArithDialect"];
}

def PromoteEvalStoragePass
    : Pass<"schedule-promote-eval-storage", "talos::sim::SimDesignOp"> {
  let summary = "Promote local evaluator storage to SSA";
  let description = [{
    After activation storage localization, expose compact reference joins,
    canonicalize constant views, promote whole values, then destructure closed
    slots accessed through static fields and promote their loads and stores.
    Only borrowed evaluators are rewritten: resumable
    actors retain their frozen continuation operands. Escaped and dynamically
    indexed slots stay addressable. Rebuild the compute graph afterward.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                          "talos::schedule::ScheduleDialect",
                          "mlir::arith::ArithDialect"];
}

def TalosSimOptimizeNativeRegionsPass
    : Pass<"talos-sim-optimize-native-regions",
           "talos::sim::SimDesignOp"> {
  let summary = "Forward generated native-region next state through SSA";
  let description = [{
    Runs after the hybrid bytecode image has been frozen and before native
    lowering. For a bounded acyclic generated activation, forwards each eligible
    immediate root-accumulator assignment through CFG block arguments and
    emits at most one stage for that root in the wait-boundary epilogue. Fixed
    slots, delayed work, dynamic frontiers, mixed part-select roots, and
    convergence SCCs remain explicit.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimForwardActivationStatePass
    : Pass<"talos-sim-forward-activation-state", "mlir::ModuleOp"> {
  let summary = "Forward state an activation wrote or read to its later reads";
  let description = [{
    Within one activation, a read of state bits that the activation itself
    wrote or read earlier takes that SSA value instead of loading again. The
    statements of an activation run in order (IEEE 1800-2023 4.6) with no
    other process interleaved (4.7 lets the simulator choose), and blocking
    updates take effect at once (4.9.3). The writes stay unchanged, so update
    events, change detection and observers see the same values. A
    must-dataflow over each function tracks, per root bit range, the value it
    currently holds; a suspension ends the activation and forgets everything.

    Net bits are known from a drive only for contribution mirrors, whose lone
    strong driver determines the net (6.6.1 Table 6-2); other drives and
    direct net writes forget the bits they may change. Connected nets
    (23.3.3.7) and, in a design with pass switches (28.8), all nets are never
    known. Variable bits are known from stores and loads. Calls, context
    imports (35.5.3) and operations with unmodeled effects forget everything.
    Nothing is forwarded below optimization level 1, in a design without a
    compute graph or with writable VPI (38.34), or in a module with
    procedural assign, force or release (10.6.1, 10.6.2).

    Computes the design facts once, then forwards each function of the design
    in a nested function pipeline. Runs in the native pipeline after
    known-state versioning, so each two-state copy and four-state body
    forwards its own values; the native pipeline state stays valid. The
    forwarded value is the one the read would load, so native bodies stay
    equivalent to the frozen bytecode image.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect", "mlir::arith::ArithDialect"
  ];
}

def OptimizeNativeWordsPass
    : Pass<"schedule-optimize-native-words", "mlir::ModuleOp"> {
  let summary = "Widen independent packed lanes into native word regions";
  let description = [{
    Detects bounded loops whose iterations operate on independent packed bit or
    word lanes, widens them into word-wide operations wrapped in
    `schedule.word.region`, and predicates simple branches within
    `predication-operation-budget`.
  }];
  let options = [Option<"predicationOperationBudget",
      "predication-operation-budget", "uint64_t", "262144",
      "Maximum operations cloned for predication retries per function">];
  let dependentDialects = ["talos::schedule::ScheduleDialect",
    "talos::sim::TalosSimulationDialect", "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect", "mlir::ub::UBDialect"];
}

def OptimizeNativeAggregatesPass
    : Pass<"schedule-optimize-native-aggregates", "::talos::sim::SimFuncOp"> {
  let summary = "Forward SSA array elements before packed lowering";
  let description = [{
    Forwards known element stores to subsequent loads on SSA unpacked arrays
    before packed lowering expands array storage.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                          "mlir::arith::ArithDialect"];
  let options = [Option<"evalOnly", "eval-only", "bool", "false",
      "Only rewrite specialized eval bodies after native frame planning">];
}
def PrepareNativeAggregatesPass
    : Pass<"schedule-prepare-native-aggregates", "mlir::ModuleOp"> {
  let summary = "Optimize native SSA arrays across functions in parallel";
  let description = [{
    Runs `schedule-optimize-native-aggregates` concurrently across eligible
    simulation functions in the module.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                          "mlir::arith::ArithDialect"];
}

def PlanNativeTransfersPass
    : Pass<"schedule-plan-native-transfers", "mlir::ModuleOp"> {
  let summary = "Expose ordered capture-copy activations before specialization";
  let description = [{
    Identifies simple capture-copy processes so they can share transfer kernels
    and skip full coroutine lowering.
  }];
  let dependentDialects = ["talos::schedule::ScheduleDialect"];
}
def ShareNativeTransfersPass
    : Pass<"schedule-share-native-transfers", "mlir::ModuleOp"> {
  let summary = "Share transfer implementations with identical capture ABIs";
  let description = [{
    Deduplicates transfer activations that share the same capture layout and
    operation shape into one shared implementation.
  }];
  let dependentDialects = ["talos::schedule::ScheduleDialect"];
}
def PrepareNativeTransferKernelsPass
    : Pass<"schedule-prepare-native-transfer-kernels", "mlir::ModuleOp"> {
  let summary = "Prepare selected transfer kernels for native lowering";
  let description = [{
    Emits callable kernel shells for planned capture-copy transfers ahead of
    native representation lowering.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "talos::schedule::ScheduleDialect",
                           "mlir::cf::ControlFlowDialect"];
}
def CoalesceNativeReadyPass
    : Pass<"schedule-coalesce-native-ready", "mlir::ModuleOp"> {
  let summary = "Combine pending-set updates before expansion";
  let description = [{
    Merges adjacent ready-set bit updates targeting the same word within a
    ready region before expansion into LLVM memory operations.
  }];
  let dependentDialects = ["talos::schedule::ScheduleDialect",
                           "mlir::arith::ArithDialect"];
}
def CacheNativePureConesPass
    : Pass<"schedule-cache-pure-cones", "mlir::ModuleOp"> {
  let summary =
      "Cache bounded pure native cones by scalar input snapshots";
  let description = [{
    Memoizes large pure scalar cones whose operation count falls between
    `minimum-cost` and `maximum-cost` using per-thread single-entry caches.
  }];
  let dependentDialects = ["mlir::LLVM::LLVMDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
  let options = [Option<"minimumCost", "minimum-cost", "uint64_t", "256",
                        "Minimum pure operation count">,
                 Option<"maximumCost", "maximum-cost", "uint64_t", "4096",
                        "Maximum cone code budget">,
                 Option<"maximumCaches", "maximum-caches", "unsigned", "128",
                        "Maximum per-thread cache records">];
}
def AnnotateCompactNativeNBAPass : Pass<"schedule-annotate-compact-nba", "mlir::ModuleOp"> {
  let summary = "Propagate native NBA metadata to consuming operations";
  let description = [{
    Attaches planned compact NBA layout metadata to the operations that stage
    or commit nonblocking assignments.
  }];
}
def SpecializeNativeCapturesPass : Pass<"schedule-specialize-native-captures", "mlir::ModuleOp"> {
  let summary = "Specialize unique process captures to constant design lookups";
  let description = [{
    Replaces process capture arguments proved to hold one fixed storage or net
    descriptor with direct context lookups, exposing constant handles to
    static-state and NBA lowering.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect"
  ];
}
def MarkCleanNativeNBAPass : Pass<"schedule-mark-clean-native-nba", "mlir::ModuleOp"> {
  let summary = "Mark NBA sites eligible for clean guarded specialization";
  let description = [{
    Annotates static NBA sites inside guarded native bodies that can use direct
    accumulation without full runtime publication while the guard holds.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect"
  ];
}
def ThinNativeGCCollectionsPass
    : Pass<"schedule-thin-gc-collections", "mlir::ModuleOp"> {
  let summary = "Keep one designated GC collection per periodic clock cycle";
  let description = [{
    Runs after the generated periodic schedule is materialized. A function
    whose designated collection points follow edges of periodic clocks keeps
    only the point after the rising edge of the clock with the shortest period;
    every other point of that function, including those at slot ends, is
    removed and reports success. The heap then reclaims deferred allocation
    pressure once per cycle (IEEE 1800-2023 8.29 leaves reclamation timing to
    the implementation). Functions without periodic points keep all of theirs.
  }];
  let dependentDialects = ["mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def LowerNativeGCCollectionsPass
    : Pass<"schedule-lower-gc-collections", "mlir::ModuleOp"> {
  let summary = "Lower designated GC collection points to the runtime dialect";
  let description = [{
    Replaces each `schedule.gc.collect` with `runtime.gc.collect` on its
    runtime context and returns the runtime status bits. Runtime-to-LLVM
    conversion then calls the runtime, which collects only when pressure is
    pending. A point guarded by an edge runs only in slots where that edge
    occurred.
  }];
  let dependentDialects = ["talos::runtime::TalosRuntimeDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def VersionKnownActivationsPass
    : Pass<"schedule-version-known-activations", "mlir::ModuleOp"> {
  let summary = "Run activations on value planes while their gated reads are known";
  let description = [{
    Gives each profitable non-suspending native activation body a two-state
    copy, entered when an entry check finds the unknown summary bits clear for
    its gated reads and known stores. Inside the copy, gated reads load only
    the value plane, known stores write only the value plane, and values proved
    known take their two-state view; all other accesses keep both planes so
    effects and values match (IEEE 1800-2023 4.3, 6.3.1, 11.4). A failed check
    runs the original four-state body.

    A copy of an already guarded variant is emitted only when residual
    unknown-plane savings exceed twice the guard and unspecialized copy cost
    (costed by transferred value width). Whole bodies rejected by the cost
    model remain eligible for smaller-region versioning.

    With `segment-size`, the body is split into segments checked at each
    segment entry together with relied-upon private slots and live-ins. With
    `checked-reads`, reads not covered by the entry check are tested at the
    load, continuing in the original body right after the load on X/Z without
    repeating or skipping effects. Packed net snapshots check only observed
    entry bits while preserving undriven Z holes (IEEE 1800-2023 6.6.1, 6.7.1,
    7.4.1).
  }];
  let options = [
    Option<"minimumBenefit", "minimum-benefit", "uint64_t", "64",
           "Smallest estimated unknown-plane work worth a copy">,
    Option<"segmentSize", "segment-size", "uint64_t", "0",
           "Operations after which a segment ends at the next cut point; 0 "
           "versions the whole body as one segment">,
    Option<"variants", "variants", "bool", "true",
           "Also version guarded two-state variants">,
    Option<"checkedReads", "checked-reads", "bool", "false",
           "Test reads the entry check cannot cover where they load">
  ];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "talos::schedule::ScheduleDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def VersionKnownRegionsPass
    : Pass<"schedule-version-known-regions", "mlir::ModuleOp"> {
  let summary = "Run loops and straight-line regions on value planes when known";
  let description = [{
    Gives each profitable region of a native activation body a two-state copy,
    entered when a check finds the region's four-state inputs known: its logic
    live-ins and the locations its reads observe. A loop switches copies at
    each header visit, so four-state iterations last only while an X/Z input is
    live. Copies preserve every effect and its order, and an X/Z input keeps
    the four-state code (IEEE 1800-2023 6.3.1, 11.4).
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "talos::schedule::ScheduleDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def SpecializeNativeEvalPass : Pass<"schedule-specialize-native-eval", "mlir::ModuleOp"> {
  let summary = "Materialize clean and two-state evaluator body variants";
  let description = [{
    Clones clean evaluator bodies for writable VPI designs without procedural
    overrides, materializes guarded two-state evaluator variants, and checks
    that Active-handoff actors and their peers remain owned by the generated
    evaluator.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "talos::runtime::TalosRuntimeDialect",
    "mlir::arith::ArithDialect", "mlir::cf::ControlFlowDialect",
    "mlir::func::FuncDialect", "mlir::LLVM::LLVMDialect",
    "mlir::math::MathDialect", "mlir::scf::SCFDialect"
  ];
}

def OptimizeNativeFunctionRegionPass
    : Pass<"talos-sim-optimize-native-function-region",
           "talos::sim::SimFuncOp"> {
  let summary = "Forward generated native-region next state in one function";
  let description = [{
    Forwards repeated immediate root-accumulator NBA writes through SSA inside
    one generated native-region `simulation.func` using the enclosing design's
    cached NBA merge-safety analysis.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let statistics = [
    Statistic<"optimizedRegions", "optimized-regions",
              "Generated native region bodies optimized">,
    Statistic<"coalescedRoots", "coalesced-nba-roots",
              "Native region roots forwarded to one boundary NBA stage">,
    Statistic<"eliminatedStages", "eliminated-nba-stages",
              "Static native root-accumulator stage sites eliminated">
  ];
}

def DestructureEvalFieldsPass
    : Pass<"schedule-destructure-eval-fields", "talos::sim::SimFuncOp"> {
  let summary = "Destructure closed local aggregate slots accessed by static fields";
  let description = [{
    Splits local `simulation.ref.alloc` aggregate slots whose uses are limited
    to static subelement views and safe loads or stores so whole-slot SSA
    promotion can eliminate them.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def PromoteEvalFunctionPass
    : Pass<"schedule-promote-eval-function", "talos::sim::SimFuncOp"> {
  let summary = "Run local storage promotion on one borrowed evaluator body";
  let description = [{
    Runs the nested storage-promotion pipeline on one borrowed evaluator
    `simulation.func` and records before/after allocation counts for its parent
    `schedule-promote-eval-storage` pass.
  }];
}

def VersionKnownActivationsFunctionPass
    : Pass<"schedule-version-known-activations-function",
           "talos::sim::SimFuncOp"> {
  let summary = "Version one activation function for two-state steady state";
  let description = [{
    Generates entry-guarded or segmented two-state fast paths for one
    nonsuspending `simulation.func` using design facts prepared by
    `schedule-version-known-activations`.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def ForwardActivationStateFunctionPass
    : Pass<"talos-sim-forward-activation-state-function",
           "talos::sim::SimFuncOp"> {
  let summary = "Forward written or read activation state in one function";
  let description = [{
    Substitutes redundant state reads with dominating SSA values inside one
    `simulation.func` using design facts prepared by
    `talos-sim-forward-activation-state`.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect"
  ];
}

def OptimizeNativeWordFunctionPass
    : Pass<"schedule-optimize-native-word-function", "talos::sim::SimFuncOp"> {
  let summary = "Prove and coalesce independent lanes in one native eval function";
  let description = [{
    Analyzes bounded loops in one `simulation.func` and coalesces independent
    word lanes into `schedule.word.region` operations using design facts
    prepared by `schedule-optimize-native-words`.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def VersionKnownRegionsFunctionPass
    : Pass<"schedule-version-known-regions-function", "talos::sim::SimFuncOp"> {
  let summary = "Version loops and straight-line regions in one function";
  let description = [{
    Creates two-state region copies inside one `simulation.func` using state
    domain facts prepared by `schedule-version-known-regions`.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::schedule::ScheduleDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

#endif
