//===- Passes.td - Simulation transformation passes -------*- tablegen -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_PASSES_TD
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_PASSES_TD

include "mlir/Pass/PassBase.td"

def TalosSimCompileRandomPlansPass
    : Pass<"talos-sim-compile-random-plans"> {
  let summary = "Compile parameterized random constraints into Boolean sampling plans";
  let description = [{
    Appends a compiled sampling plan to each random solve and cyclic sample
    program, including IEEE floating-point arithmetic and real coordinates. Runs
    per function right after constraint lowering; existing plans are kept. Z3
    bit-blasts at compile time so native, bytecode, and Wasm targets only bind
    inputs and sample ranks. Unsupported expressions fail with a diagnostic.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimSpecializeWaitsPass
    : Pass<"talos-sim-specialize-waits", "talos::sim::SimDesignOp"> {
  let summary = "Use ordinary waits for stable virtual interface members";
  let description = [{
    Replaces dynamic virtual-interface signal waits with direct waits on the
    underlying signal when the virtual interface binding is constant (IEEE
    1800-2023 25.9).
  }];
  let dependentDialects = ["mlir::cf::ControlFlowDialect", "mlir::arith::ArithDialect"];
}

def TalosSimSimplifyBodiesPass
    : Pass<"talos-sim-simplify-bodies", "talos::sim::SimDesignOp"> {
  let summary =
      "Simplify simulation bodies using sparse bit and dense memory analyses";
  let description = [{
    Eliminates redundant termination polls, folds known bit operations, and
    simplifies local memory accesses within each simulation function using
    demanded-bit, logic-bit, and dense source-memory analyses.
  }];
  let options = [Option<
      "vpi", "vpi", "std::string", "\"full\"",
      "VPI observability mode: off, read, or full">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimUnrollBoundedLoopsPass
    : Pass<"talos-sim-unroll-bounded-loops", "talos::sim::SimFuncOp"> {
  let summary = "Unroll small constant-trip, non-suspending CFG loops";
  let description = [{
    Unrolls constant-trip, non-suspending loops whose estimated unrolled cost
    fits within `maximum-loop-size`, exposing constant indices and straight-line
    combinational logic to later passes.
  }];
  let options = [Option<"maximumLoopSize", "maximum-loop-size", "uint64_t", "16384",
                        "Maximum simplified weighted cost per complete loop nest "
                        "before packed expansion (zero disables unrolling)">];
  let dependentDialects = ["mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def TalosSimMarkBoundedLoopsPass
    : Pass<"talos-sim-mark-bounded-loops", "talos::sim::SimFuncOp"> {
  let summary = "Record termination marks for bounded induction loops";
  let description = [{
    Marks every constant-induction, non-suspending CFG loop whose exit is proved
    in closed form, including loops too large to unroll. Restores a dedicated
    latch block only where needed to prove the loop. Schedule classification
    uses the mark to distinguish bounded loops from unbounded loops that can
    stall the event scheduler (IEEE 1800-2023 12.7.6).
  }];
  let dependentDialects = ["mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def TalosSimAnnotateSteadyUnknownPass
    : Pass<"talos-sim-annotate-steady-unknown", "talos::sim::SimDesignOp"> {
  let summary = "Record storage bits expected to hold X/Z in steady state";
  let description = [{
    Sets `simulation.steady_unknown` on each storage declaration with bits that
    stay X/Z once the design runs (IEEE 1800-2023 6.8, Table 6-7): fields never
    assigned and bits written only from such bits or X/Z. The generated unknown
    summary checks this mask at run time so gated copies can load those bits as
    a constant X. Records nothing under writable VPI. Run before bytecode
    encoding.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"full\"",
                        "VPI observability mode: off, read, or full">];
  let statistics = [Statistic<"numRoots", "roots",
                              "Storage roots with bits that stay X/Z">,
                    Statistic<"numBits", "bits", "Bits that stay X/Z">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimMarkContributionMirrorsPass
    : Pass<"talos-sim-mark-contribution-mirrors", "talos::sim::SimDesignOp"> {
  let summary = "Record drivers whose contribution slot equals their net";
  let description = [{
    Sets `simulation.contribution_mirrors_net` on each driver declaration proved
    to be the lone strong contribution to every bit it drives, on a wire that
    nothing can force or release, with only immediate constant-slice drives
    (IEEE 1800-2023 6.6.1, Table 6-2). The runtime can then read the net in its
    place and native drives can skip storing the contribution slot. Records
    nothing under writable VPI, which can force any net (38.34) and later
    release it (10.6.2). Run before bytecode encoding.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"full\"",
                        "VPI observability mode: off, read, or full">];
  let statistics = [Statistic<"numDrivers", "drivers",
                              "Drivers whose slot mirrors their net">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimMarkStateOnlyWaitsPass
    : Pass<"talos-sim-mark-state-only-waits", "talos::sim::SimDesignOp"> {
  let summary = "Mark the waits of processes that change only variables";
  let description = [{
    Marks the implicit wait of a combinational process (always_comb,
    always_latch, a whole always @*, a continuous assignment or a port), and the
    only wait of an initial procedure that reaches it once, with
    `schedule.state_only_wait` if the run from there to the next wait, with all
    that it calls, changes nothing but variables and nets that hold bits, and
    does the same each time that it begins with the same state. The runtime
    notes output, new processes and triggered events itself, so these are
    allowed. A write to an object, a container or a string variable, a random
    draw, foreign code, a virtual call and every operation that the pass does
    not know leave the wait unmarked, and so does a value that the process
    carries over the wait.

    In a time step that does not end, the runtime leaves out a run from a marked
    wait that would change nothing (IEEE 1800-2023 4.7, 9.4.2). Run after the
    last pass that fuses processes or changes what one does, and before bytecode
    encoding, which records the mark.
  }];
  let statistics = [Statistic<"numWaits", "waits", "Waits marked">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimInsertGCPollsPass
    : Pass<"talos-sim-insert-gc-polls", "mlir::ModuleOp"> {
  let summary = "Place managed-heap collection polls for polled collection";
  let description = [{
    Under polled collection, compiled code exposes its managed values to the
    collector only at `simulation.gc.safepoint` polls and at calls that may
    reach one. Allocation records pressure without collecting; the heap
    reclaims at polls, between activations, and at designated schedule points
    (IEEE 1800-2023 8.29 leaves reclamation timing to the implementation).

    Places a poll before the first allocation of every block on a control-flow
    cycle that does not suspend, before every allocating call that may re-enter
    its caller, and at the entry of every allocating DPI export. Marks calls
    that cannot reach a poll `simulation.gc_poll_free` and marks the module
    `simulation.gc_polled` so root instrumentation registers managed values
    only where a collection can observe them. Rerunning the pass adds nothing.
  }];
  let statistics = [
    Statistic<"numPolls", "polls", "Collection polls placed">,
    Statistic<"numPollFreeCalls", "poll-free-calls",
              "Calls proven unable to reach a collection poll">
  ];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimPruneOwnUpdateWaitsPass
    : Pass<"talos-sim-prune-own-update-waits", "talos::sim::SimDesignOp"> {
  let summary = "Leave out of a wait the variables that only its process writes";
  let description = [{
    An always_comb or always_latch procedure does not wait for what it writes
    itself (IEEE 1800-2023 9.2.2.2.1). If a nonblocking assignment may write
    what such a procedure watches, `schedule.own_updates_ignored_wait` tells the
    runtime to compare the process of each update with the one that waits,
    which needs the runtime scheduler. This pass leaves out of the wait each
    part of a variable written by the process alone, and removes the attribute
    if no own update can reach what is left. A process whose wait has nothing
    left returns, as one without inputs does.

    A value that an application puts on such a part does not start the process
    either, as the block does not wait for what it writes (9.2.2.2.1 b).

    A block that calls a task still waits for what the task writes. Where no
    own update can reach its wait, `simulation.process.own_updates` goes too.

    With `vpi=full` the application can also write in a callback while the
    process runs. The process did not write that, so its wait gets
    `schedule.takes_client_changes` if it ignores the changes of that time.
    Run after the tasks and functions of a process are part of its body, and
    before a copy of a variable can take the place of the variable in a wait.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"off\"",
                        "VPI observability mode: off, read, or full">];
  let statistics = [Statistic<"numStaticWaits", "static-waits",
                              "Waits that no own update can reach any more">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimRefineContinuousSensitivityPass
    : Pass<"talos-sim-refine-continuous-sensitivity", "talos::sim::SimDesignOp"> {
  let summary = "Wait only for the bits that combinational processes read";
  let description = [{
    Narrows change watches for stateless, single-writer continuous assignments
    (IEEE 1800-2023 10.3.2) when handle analysis bounds every RHS load and dense
    analysis proves the store executes before suspension. Dynamic selections
    keep their full static parent range, and port-copy cohorts keep their
    watches.

    An `always_comb` or `always_latch` procedure waits for everything its text
    reads, including untaken branches, and for the longest static prefix of a
    select (IEEE 1800-2023 9.2.2.2.1, 11.5.3). Where an extra run is proved
    unobservable, the wait drops bits the remaining body cannot read; the same
    applies to branching continuous assignments.

    A wait changes only if it covers every bit the process reads, keeping one
    watch per original watch (the smallest packed range or aggregate covering
    the needed bits) unless the design writes two parts and the gap between
    them separately. Requires VPI off and unambiguous storage bindings. Run
    after simplification and before compute-graph construction.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"full\"",
                        "VPI observability mode: off, read, or full">];
  let statistics = [Statistic<"numRefined", "refined",
                              "Continuous processes with narrower wakeups">,
                    Statistic<"numNarrowed", "narrowed",
                              "Processes that no longer wait for unread bits">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimThreadSuspensionPass
    : Pass<"talos-sim-thread-suspension", "talos::sim::SimFuncOp"> {
  let summary = "Thread promoted SSA state through suspension continuations";
  let description = [{
    Passes SSA values that stay live across a suspending terminator as explicit
    continuation operands so each resumed activation receives its live state
    without relying on cross-suspension dominance.
  }];
  let options = [
    Option<"specializeHandleTails", "specialize-handle-tails", "bool", "false",
           "Expose edge-specific static references before graph construction">,
    Option<"activePreemptionsOnly", "active-preemptions-only", "bool", "false",
           "Only thread processes with an implementation Active preemption">,
    Option<"evalSchedule", "eval-schedule", "bool", "false",
           "Gates without delays are expected to run in the eval schedule">
  ];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimExpandManagedSelectsPass
    : Pass<"talos-sim-expand-managed-selects", "talos::sim::SimDesignOp"> {
  let summary = "Branch on a selected string, container or class handle";
  let description = [{
    Native lowering needs a branch where a process selects a managed handle, and
    the branch splits a block. A compute graph names the blocks of processes by
    their position, so this pass runs before the final graph is derived. It
    changes only functions with graph fragments, and drops the current graph if
    it changes one.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimPrivateArgumentCopiesPass
    : Pass<"talos-sim-private-argument-copies", "talos::sim::SimDesignOp"> {
  let summary = "Give callers that must not write private arguments of static functions";
  let description = [{
    A call of a static function stores its arguments in their static variables
    where other code can see them (IEEE 1800-2023 13.4.2). A postponed display
    (4.4.2.9) and the delay evaluator of a net must not write. They call private
    implementations, in which the argument is a local variable. The pass refuses
    a call in which other code than the function itself can use the variable. It
    leaves no function marked, and then reports what still changes a variable,
    net or object in the Postponed region (4.4.2.9). It runs before
    optimizations, which can remove such a write.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimResolveCallerRegionsPass
    : Pass<"talos-sim-resolve-caller-regions", "talos::sim::SimDesignOp"> {
  let summary = "Resolve the executing thread's region for subroutines and their procedural children";
  let description = [{
    Propagates Active vs. Reactive execution region membership across
    subroutine calls and spawned procedural children so timing controls and
    nonblocking updates target the caller's region (IEEE 1800-2023 4.4.2, 24.3).
  }];
}

def TalosSimSymbolDCEPass
    : Pass<"talos-sim-symbol-dce", "talos::sim::SimDesignOp"> {
  let summary = "Erase the symbols of a design that nothing uses";
  let description = [{
    Erases the same symbols as MLIR's symbol-dce: starting from the symbols
    that cannot be discarded and from every operation that is not a symbol,
    marks each symbol a live operation references as live, and erases the
    discardable symbols left unmarked. MLIR collects each operation's symbol
    uses by walking its whole attribute dictionary, which an operation that
    keeps its attributes as properties rebuilds on every request; this pass
    reads the attributes in place and searches each distinct attribute value
    once.
  }];
  let options = [
    Option<"check", "check", "bool", "false",
           "Also collect the symbol uses of each live operation with MLIR's "
           "walk and fail when the two differ">
  ];
}

def TalosSimSCCPPass
    : Pass<"talos-sim-sccp", "talos::sim::SimDesignOp"> {
  let summary = "Propagate constants across simulation code-unit boundaries";
  let description = [{
    Runs MLIR sparse conditional constant propagation within each simulation
    code unit and exchanges constants across direct calls, process spawns, and
    returns until a fixed point is reached.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"vpi", "vpi", "std::string", "\"off\"",
           "VPI observability mode: off, read, or full">
  ];
}

def TalosSimFoldSelectionTestsPass
    : Pass<"talos-sim-fold-selection-tests", "talos::sim::SimFuncOp"> {
  let summary = "Fold bounds tests of part-selects that index ranges decide";
  let description = [{
    Folds a comparison of the index of a dynamic part-select with a constant
    where the integer range of the index at that point, from loop bounds and
    dominating branches, gives one result. IEEE 1800-2023 11.5.1 is unchanged:
    a test that the ranges do not decide stays.
  }];
  let dependentDialects = ["mlir::arith::ArithDialect"];
}

def TalosSimFoldSmallDomainsPass
    : Pass<"talos-sim-fold-small-domains", "talos::sim::SimFuncOp"> {
  let summary = "Decide two-state conditions over every value of a small input domain";
  let description = [{
    Evaluates each branch and select condition computed from at most 16 bits
    of two-state values for every value of those bits that its dominating
    branch edges admit, and replaces a condition that takes one value on all
    of them with that constant. A unique or priority case or if whose items
    cover every two-state value without overlap thereby loses its violation
    check and dead default (IEEE 1800-2023 12.4.2, 12.5.3). Bounded symbolic
    comparisons also prove disjoint masked match counts, including alternatives
    within one case item. Exact four-state case equality compares both value
    and unknown planes symbolically; it retains no-match checks and does not
    treat X or Z as a binary value (11.4.5, 12.5).
  }];
  let statistics = [Statistic<"numFolded", "folded",
                              "Conditions replaced by constants">];
  let dependentDialects = ["mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def TalosSimPropagateInitializedStoragePass
    : Pass<"talos-sim-propagate-initialized-storage",
           "talos::sim::SimDesignOp"> {
  let summary = "Propagate initialized scalar storage through whole and sliced reads";
  let description = [{
    Proves the value every read of a storage sees: a constant whole-storage
    initializer that executes before process startup (including stores
    inlined into the root initializer), or the default 0 of two-state storage
    without one (IEEE 1800-2023 6.8, Table 6-7). A later write is admitted only
    when it runs on a branch edge whose condition, with every read at that
    value, excludes it, so that no later write ever runs. Replaces whole and
    fixed packed-slice reads while preserving four-state X/Z planes and the
    observable initializing store. Other later writes, opaque aliases,
    initializer reads, and externally writable state prevent propagation.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect"
  ];
  let options = [
    Option<"vpi", "vpi", "std::string", "\"off\"",
           "VPI observability mode: off, read, or full">
  ];
}

def TalosSimAliasPortConnectionsPass
    : Pass<"talos-sim-alias-port-connections",
           "talos::sim::SimDesignOp"> {
  let summary = "Share storage across VPI-invisible single-driver port copies";
  let description = [{
    Removes implicit port-connection copy processes of the form
    `[subelement] load [subelement] store; suspend.change source` spawned by
    the root initializer. The side that is a whole storage root is replaced
    everywhere by the other side: a plain connection redirects its sink to
    the source root. With `elements`, an input from an array element
    redirects its sink to that element, and an output into an array element
    redirects the child's output storage. Requires VPI off, no extended VCD
    ($dumpports), no other writer of the eliminated sink or of the target element,
    no force/release on either side, and identical types. While a waveform
    dump may name it, an eliminated root keeps its declaration and names the
    surviving bits (waveform_source). Copies feeding a
    self-settling process, and the first copies below delay-driven roots,
    are kept for generated-eval ownership and fanout.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
  let statistics = [
    Statistic<"numCandidates", "candidates", "Port copy candidates examined">,
    Statistic<"numAliased", "aliased", "Port copy processes eliminated">
  ];
  let options = [
    Option<"vpi", "vpi", "std::string", "\"full\"",
           "VPI observability mode: off, read, or full">,
    Option<"elements", "elements", "bool", "false",
           "Also alias constant-index element connections. Consumers then "
           "select their element from the parent root; generated eval does "
           "not yet certify every such body or shared-root writer set">
  ];
}

def TalosSimCoalesceContinuousDriversPass
    : Pass<"talos-sim-coalesce-continuous-drivers", "talos::sim::SimDesignOp"> {
  let summary = "Merge continuous assignments to adjacent slices of one net";
  let description = [{
    Merges continuous-assignment processes driving adjacent, disjoint static
    slices of one plain strong wire (such as per-bit assignments from a
    generate loop, IEEE 1800-2023 27.4) into one process and one driver
    (10.3.2, 4.7, 6.6.1), including on port-collapsed nets (23.3.3.7) unless a
    member reads a collapsed alias of the run. Within a merged process, a
    member reading another member's slice takes that value unless VPI may
    deposit (38.34) or the design may force (10.6.2). Continuous assignments to
    adjacent slices of one variable (6.5) merge similarly except under writable
    VPI.

    Pure, trap-free branching bodies such as `?:` (11.4.11, 11.3.5) are
    if-converted. Isomorphic bit lanes (contiguous reads, extracts, broadcasts,
    constants, bitwise ops, two-state bit selects, four-state `?:` via
    `logic.bitwise_mux`, and transposed reductions) are widened into word
    operations up to 64 bits. Requires no extended VCD (`$dumpports`) and an
    unscheduled design.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
  let statistics = [
    Statistic<"numMerged", "merged", "Continuous assignments merged">,
    Statistic<"numRuns", "runs", "Merged processes created">
  ];
  let options = [
    Option<"vpi", "vpi", "std::string", "\"full\"",
           "VPI observability mode: off, read, or full">
  ];
}

def TalosSimForwardCopyProcessesPass
    : Pass<"talos-sim-forward-copy-processes", "talos::sim::SimDesignOp"> {
  let summary = "Substitute single-driver continuous assignments into readers";
  let description = [{
    Substitutes pure single-driver continuous assignments and port copies to
    nets or design-lifetime variables with no dynamic access or external
    observer directly into their readers (IEEE 1800-2023 4.3, 4.7, 4.9.1,
    6.6.1, 9.2.2.2.1, 9.4.2, 10.3.2): reads become views or clones of the RHS,
    waits watch the operands, and the copy process becomes dead. Safe
    short-circuit arms are normalized to selects within the cloning budget
    while preserving X/Z. Operands must be transient-free (at most one write
    per bit per activation or NBA window), or every affected reader must be
    combinational with no observable effect from extra evaluations. Complete
    disjoint strong partitions also forward two-state packed values (6.6.1,
    11.4.12, 11.8.1).

    In closed models, a separate pass-level proof can remove a deferred
    assertion's final report when its predicate holds for every settled
    two-state value of its undelayed continuous equations (16.4--16.4.2), while
    keeping active loads, flushes, and other reports intact.

    With `closed-model`, an inductive never-Z proof over variable defaults and
    writes also lets disjoint `casez` labels drop their multiple-match check
    while keeping X, no-match, and possible-Z checks (6.8, 7.2.2, 7.4.5,
    12.5.1, 12.5.3). Requires VPI off and leaves designs with an existing
    compute graph or native schedule plans unchanged.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect",
                           "mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
  let statistics = [
    Statistic<"numEliminated", "eliminated", "Copy processes eliminated">,
    Statistic<"numFinalReports", "final-reports",
              "Final deferred reports proven unreachable at Postponed">,
    Statistic<"numDisjointChecks", "disjoint-checks",
              "Match-count conditions proved disjoint">
  ];
  let options = [
    Option<"closedModel", "closed-model", "bool", "false",
           "Assume all model mutation is represented in the design">,
    Option<"census", "census", "bool", "false",
           "Only report the candidates">,
    Option<"maximumRounds", "maximum-rounds", "unsigned", "8",
           "Rounds of leaf elimination for chains of copies">,
    Option<"maximumClones", "maximum-clones", "unsigned", "256",
           "Expression operations times readers a sink may duplicate">
  ];
}

def TalosSimDevirtualizeClassCallsPass
    : Pass<"talos-sim-devirtualize-class-calls",
           "talos::sim::SimDesignOp"> {
  let summary = "Resolve known and monomorphic class method dispatches";
  let description = [{
    Tracks non-null dynamic classes through allocation, checked casts, and
    shallow copies, and finds monomorphic targets in final or non-overridden
    hierarchies. Rewrites uniquely resolved virtual calls to direct simulation
    calls while keeping a guarded virtual path for potentially null receivers.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"preserveAllMethods", "preserve-all-methods", "bool", "false",
           "Keep every prepared class method for lowering inspection">
  ];
}

def TalosSimPruneVPIInventoryPass
    : Pass<"talos-sim-prune-vpi-inventory", "talos::sim::SimDesignOp"> {
  let summary = "Remove VPI reflection metadata when no design database reads it";
  let description = [{
    Erases VPI object-model relation and definition records, along with
    expression and member declarations referenced only by them. Run only when
    VPI is disabled; waveform dumps keep the metadata they need.
  }];
}

def TalosSimCaptureObserverValuesPass
    : Pass<"talos-sim-capture-observer-values", "talos::sim::SimDesignOp"> {
  let summary = "Pass a wait observer the value of an automatic only its "
                "suspended process can write";
  let description = [{
    A binding made right before the suspension that consumes its observer
    passes the value of a private automatic cell (every use a whole load, a
    store into it, or an observer binding) instead of a reference to it, when
    every binding of that private evaluator qualifies at that position and the
    evaluator only loads the formal whole. The owning process is suspended
    while the observer is bound, so nothing writes the cell (IEEE 1800-2023
    13.3.1, 13.4.2), and the cell no longer escapes. Two-state values of at
    most 64 bits only. A wait statement that tests its condition in place
    stops watching such cells, of any type, for the same reason (9.4.3).
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
  let statistics = [
    Statistic<"capturesByValue", "captures-by-value",
              "Observer captures passed by value">
  ];
}

def TalosSimPruneAssignedContainersPass
    : Pass<"talos-sim-prune-assigned-containers", "talos::sim::SimDesignOp"> {
  let summary = "Copy containers without a comparison where nothing waits";
  let description = [{
    An assignment of the same value is no event (IEEE 1800-2023 9.4.2).
    Remove the comparison with the old array when no process can be waiting
    on its storage. Keep it if the destination or a watch may alias. A copy
    of an array that nothing else uses goes with the comparison.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimNarrowMonitorReadsPass
    : Pass<"talos-sim-narrow-monitor-reads", "talos::sim::SimDesignOp"> {
  let summary = "Have a $monitor watch only the bits that its arguments show";
  let description = [{
    A $monitor displays only when the value of an argument differs from what it
    displayed last (IEEE 1800-2023 21.2.3), so the bits of a variable that no
    argument uses need no look. If a monitor reads a variable or net only through
    constant selections, the dependency becomes that part of it.

    How often a monitor evaluates an argument with an effect can be seen. Such a
    monitor, and one that calls, keeps its dependencies, so that the
    optimizations do not change that.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimReportMonitorReadsPass
    : Pass<"talos-sim-report-monitor-reads", "talos::sim::SimDesignOp"> {
  let summary = "Find what a $monitor waits for";
  let description = [{
    A $monitor evaluates its arguments at the end of a time step in which
    something that they read changed (IEEE 1800-2023 21.2.3). This pass has its
    wait name each variable and net that the monitor or a subroutine that it
    calls reads, and has the evaluation report the rest, with
    `simulation.monitor.read`: the signal of the instance that a virtual
    interface selects, a net whose strength is shown and does not follow from its
    value (21.2.1.4), a variable whose sampled value is read, a process whose
    random state is read (18.13.4), a sample ring of a clocking event (14.13,
    16.9.3), and that a value may differ in each time step, as that of
    `x + $time`.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimFindReadOnlyConditionsPass
    : Pass<"talos-sim-find-read-only-conditions", "talos::sim::SimDesignOp"> {
  let summary = "Mark the wait conditions whose evaluation writes nothing";
  let description = [{
    A process in a wait statement tests the condition when it runs (IEEE
    1800-2023 9.4.3), so it may test it more often than the condition changes.
    That is right only if a test writes nothing: two processes whose conditions
    call one function that counts its calls would wake each other for ever.
    The observer of a condition is marked `simulation.observer_reads_only` if it
    writes nothing and controls no process, itself or through a subroutine it
    calls; an unknown effect counts as a write. The runtime evaluates any other condition once
    for each change that it depends on, where the change is made. This runs
    before any optimization, so that the answer does not depend on them.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimReportCalleeReadsPass
    : Pass<"talos-sim-report-callee-reads", "talos::sim::SimDesignOp"> {
  let summary = "Call copies of a wait's subroutines that report what they "
                "read";
  let description = [{
    An event expression or wait condition is evaluated again when an object
    member, an aggregate element, or the size of a dynamically sized array
    that a method or function it calls reads changes (IEEE 1800-2023 9.4.2).
    A call marked `reports_callee_reads` calls a copy of its callee that
    reports each class property it loads and each dynamic array, queue or
    associative array it reads, and whose own calls call such copies. A
    virtual call tests the receiver's dynamic class and calls the copy of the
    implementation it selects.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
}

def TalosSimCopyRefArgumentsPass
    : Pass<"talos-sim-copy-ref-arguments", "talos::sim::SimDesignOp"> {
  let summary = "Pass a private automatic to a function's ref formal by "
                "value and copy the final value back";
  let description = [{
    A call passes the value of a private automatic cell (every use a whole
    load, a store into it, or one reference of its own type passed to a call
    whose callee only loads and stores that formal whole) to a clone of the
    function that takes the formal by value and returns its final value. A
    function returns without suspending (IEEE 1800-2023 13.4), the processes
    it spawns cannot use the formal (9.3.2), and nothing else can name the
    automatic (6.21, 13.3.1, 13.4.2), so the caller and the function see the
    same changes (13.5.2), and the cell no longer escapes. The rewritten calls
    drop their VPI call sites: run this only without VPI, whose frames show
    the source (37.43).
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
  let statistics = [
    Statistic<"argumentsCopied", "arguments-copied",
              "Ref arguments passed by value and copied back">,
    Statistic<"functionsCopied", "functions-copied",
              "Functions cloned to take ref arguments by value">
  ];
}

def TalosSimEliminateDeadCapturesPass
    : Pass<"talos-sim-eliminate-dead-captures",
           "talos::sim::SimDesignOp"> {
  let summary = "Remove unused private simulation entry arguments";
  let description = [{
    Solves argument liveness across direct call and spawn boundaries and
    removes dead private captures and formals from functions, processes, and
    invocation sites. Keeps context arguments and externally observable ABIs.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
  let options = [
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit remarks for pinned ABIs">
  ];
}

def TalosSimEliminateDeadBoundariesPass
    : Pass<"talos-sim-eliminate-dead-boundaries",
           "talos::sim::SimDesignOp"> {
  let summary = "Remove dead private simulation function boundaries and calls";
  let description = [{
    Solves whole-design demand across direct function arguments, results,
    calls, returns, and process spawns. Removes dead private ABI positions at
    every boundary and erases calls to discardable zero-time functions whose
    results are unused. Keeps context arguments and externally observable ABIs.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
  let options = [
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit remarks for pinned ABIs">
  ];
}

def TalosSimInlinePass
    : Pass<"talos-sim-inline", "talos::sim::SimDesignOp"> {
  let summary = "Propagate control and inline profitable zero-time calls";
  let description = [{
    Uses MLIR's SCC inliner with Talos legality checks, growth budgets, and
    optimization-level presets. Calls that transitively carry process control
    are always inlined; ordinary calls follow the selected preset. With
    `synchronous-tasks`, enabling a task that never suspends becomes a call to
    a function copy of the task (IEEE 1800-2023 13.3).
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"optLevel", "opt-level", "unsigned", "3",
           "Profitability preset from 0 (mandatory control only) through 3">,
    Option<"tinyCost", "tiny-cost", "int64_t", "-1",
           "Override the preset tiny-leaf weighted cost threshold">,
    Option<"specializationCost", "specialization-cost", "int64_t", "-1",
           "Override the specialization-candidate weighted cost threshold">,
    Option<"callerGrowthPercent", "caller-growth-percent", "int64_t", "-1",
           "Override caller growth percentage budget">,
    Option<"callerGrowthConstant", "caller-growth-constant", "int64_t", "-1",
           "Override caller fixed weighted-growth budget">,
    Option<"designGrowthPercent", "design-growth-percent", "int64_t", "-1",
           "Override design growth percentage budget">,
    Option<"designGrowthConstant", "design-growth-constant", "int64_t", "-1",
           "Override design fixed weighted-growth budget">,
    Option<"maxIterations", "max-iterations", "int64_t", "-1",
           "Override the maximum SCC inlining iterations">,
    Option<"synchronousTasks", "synchronous-tasks", "bool", "false",
           "Call nonsuspending tasks as functions (their activations have no "
           "observable frame without VPI)">,
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit a remark explaining every missed inline opportunity">
  ];
}

def DevirtualizeFunctionCallsPass
    : Pass<"talos-sim-devirtualize-function-calls", "talos::sim::SimFuncOp"> {
  let summary = "Devirtualize class calls in one simulation function";
  let description = [{
    Rewrites virtual and managed direct calls inside one `simulation.func`
    using the parent design's cached class dispatch targets.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let statistics = [
    Statistic<"exactCalls", "exact-calls",
              "Virtual calls resolved from exact non-null classes">,
    Statistic<"monomorphicCalls", "monomorphic-calls",
              "Virtual calls resolved from closed-world monomorphic hierarchies">,
    Statistic<"guardedCalls", "guarded-calls",
              "Monomorphic calls guarded to preserve null-dispatch failure">,
    Statistic<"directCalls", "direct-calls",
              "Managed direct calls normalized to ordinary calls">,
    Statistic<"unresolvedCalls", "unresolved-calls",
              "Virtual calls retained conservatively">,
    Statistic<"exactTaskCalls", "exact-task-calls",
              "Virtual task calls resolved from exact non-null classes">,
    Statistic<"monomorphicTaskCalls", "monomorphic-task-calls",
              "Virtual task calls resolved from closed-world monomorphic hierarchies">,
    Statistic<"guardedTaskCalls", "guarded-task-calls",
              "Monomorphic task calls guarded to preserve null-dispatch failure">,
    Statistic<"unresolvedTaskCalls", "unresolved-task-calls",
              "Virtual task calls retained conservatively">
  ];
}

def PropagateInitializedStorageFunctionPass
    : Pass<"talos-sim-propagate-initialized-storage-function",
           "talos::sim::SimFuncOp"> {
  let summary = "Replace proven constant-initialized storage loads in one function";
  let description = [{
    Rewrites `simulation.ref.load` operations in one `simulation.func` using
    the enclosing design's cached initialized-storage replacement map.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect"
  ];
}

def TalosSimPromoteLocalViewsPass
    : Pass<"talos-sim-promote-local-views", "talos::sim::SimFuncOp"> {
  let summary = "Rewrite nonescaping local aggregate and packed views as whole-value updates";
  let description = [{
    Replaces nonescaping local array, subelement, and packed slice views on
    `simulation.ref.alloc` with whole-value loads, value-level extracts and
    inserts, and whole-value stores so `mem2reg` can promote the allocation
    to SSA values while preserving overlapping-slice and out-of-range index
    semantics (IEEE 1800-2023 6.21, 7.4.5, 11.5.1). Computes dominance once
    per function when control boundaries are present.
  }];
  let dependentDialects = [
    "mlir::arith::ArithDialect",
    "talos::sim::TalosSimulationDialect"
  ];
}

#endif
