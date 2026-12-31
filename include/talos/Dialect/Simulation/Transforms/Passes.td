//===- Passes.td - Simulation transformation passes -------*- tablegen -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_PASSES_TD
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_PASSES_TD

include "mlir/Pass/PassBase.td"

def TalosSimCompileRandomPlansPass
    : Pass<"talos-sim-compile-random-plans"> {
  let summary = "Compile parameterized random arithmetic into exact Boolean plans";
  let description = [{
    Appends a compiled sampling plan to every exact random solve and cyclic
    sample program nested under the anchor, including typed IEEE arithmetic
    and numeric real coordinates. Constraint lowering emits the residual
    programs; the lowering pipeline runs this pass on each function right
    after it. Existing compiled bundles are retained. Compiler Z3 performs all
    bit blasting; native, bytecode and WASM targets only bind inputs and sample
    exact ranks. Unsupported expressions are diagnosed instead of retaining an
    incomplete search or interpreting floating arithmetic with integral
    semantics.
  }];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimSpecializeWaitsPass
    : Pass<"talos-sim-specialize-waits", "talos::sim::SimDesignOp"> {
  let summary = "Use ordinary waits for stable virtual interface members";
  let dependentDialects = ["mlir::cf::ControlFlowDialect", "mlir::arith::ArithDialect"];
}

def TalosSimSimplifyBodiesPass
    : Pass<"talos-sim-simplify-bodies", "talos::sim::SimDesignOp"> {
  let summary =
      "Simplify semantic bodies using sparse bits and dense memory SSA facts";
  let options = [Option<
      "vpi", "vpi", "std::string", "\"full\"",
      "External observation/mutation contract: off, read, or full">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimUnrollBoundedLoopsPass
    : Pass<"talos-sim-unroll-bounded-loops", "talos::sim::SimFuncOp"> {
  let summary = "Unroll small constant-trip, non-suspending CFG loops";
  let options = [Option<"maximumLoopSize", "maximum-loop-size", "uint64_t", "16384",
                        "Maximum simplified weighted cost per complete loop nest "
                        "before packed expansion (zero disables unrolling)">];
  let dependentDialects = ["mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def TalosSimMarkBoundedLoopsPass
    : Pass<"talos-sim-mark-bounded-loops", "talos::sim::SimFuncOp"> {
  let summary = "Record the termination proof for bounded induction loops";
  let description = [{
    Marks every constant-induction, non-suspending CFG loop whose exit is proven
    in closed form, including loops the unroller refused to replicate because
    their trip count or body size exceeded its budget. The mark carries no
    iteration count. The only IR change is restoring a latch block that
    canonicalization folded away, and only where that proves a loop
    (createProvenDedicatedLatches). The mark lets schedule-group classification
    distinguish such a loop from an unbounded control loop, which IEEE
    1800 12.7.6 describes as able to hang the event scheduler.
  }];
  let dependentDialects = ["mlir::arith::ArithDialect",
                           "mlir::cf::ControlFlowDialect"];
}

def TalosSimAnnotateSteadyUnknownPass
    : Pass<"talos-sim-annotate-steady-unknown", "talos::sim::SimDesignOp"> {
  let summary = "Record the storage bits expected to hold X/Z in steady state";
  let description = [{
    Sets `simulation.steady_unknown` on each storage declaration with bits
    that hold X/Z once the design runs (SteadyUnknownAnalysis; IEEE
    1800 6.8, Table 6-7): fields a design never assigns, and bits that
    the repeating writes fill only with such bits or X/Z. The fact is a
    guess the generated unknown summary validates at run time: a root whose
    unknown plane matches it exactly lets gated copies load those bits as a
    constant X. A writable VPI contract records nothing. Run on the
    canonical design, before bytecode encoding freezes the processes the
    fact covers.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"full\"",
                        "External observation/mutation contract: off, read, or full">];
  let statistics = [Statistic<"numRoots", "roots",
                              "Storage roots with bits that stay X/Z">,
                    Statistic<"numBits", "bits", "Bits that stay X/Z">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimMarkContributionMirrorsPass
    : Pass<"talos-sim-mark-contribution-mirrors", "talos::sim::SimDesignOp"> {
  let summary = "Record the drivers whose contribution slot equals their net";
  let description = [{
    Sets `simulation.contribution_mirrors_net` on each driver declaration
    that ContributionMirrorAnalysis proves to be the lone strong contribution
    to every bit it drives, on a wire that nothing can force or release, with
    only immediate drives of constant slices (IEEE 1800-2023 6.6.1, Table
    6-2). Such a slot always equals the net bits, so the runtime reads the net
    in its place and native drives skip the store. A writable VPI contract
    records nothing: it can force any net (38.34), and release must then
    restore the drivers' values (10.6.2). Run on the canonical design, before
    bytecode encoding records the fact in the image.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"full\"",
                        "External observation/mutation contract: off, read, or full">];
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
    reach one. Allocation records pressure but never collects; the heap
    reclaims at polls, between activations, and at designated schedule points.
    IEEE 1800 8.29 leaves the timing of reclamation to the
    implementation.

    The pass places a poll before the first allocation of every block on a
    control-flow cycle that avoids each suspension returning to the scheduler,
    before every allocating call that may re-enter its caller, and at the entry
    of every allocating DPI export, so garbage between two collection
    opportunities stays bounded. Every call into compiled code that cannot
    reach a poll is marked `simulation.gc_poll_free`, and the module is marked
    `gc.polled`; root instrumentation then registers managed values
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
    part of a variable that ProcessWriteAnalysis proves to be written by the
    process alone, and removes the attribute if no own update can reach what is
    left. A process whose wait has nothing left returns, as one without inputs
    does.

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
                        "External observation/mutation contract">];
  let statistics = [Statistic<"numStaticWaits", "static-waits",
                              "Waits that no own update can reach any more">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimRefineContinuousSensitivityPass
    : Pass<"talos-sim-refine-continuous-sensitivity", "talos::sim::SimDesignOp"> {
  let summary = "Wait only for the bits that combinational processes read";
  let description = [{
    Narrow change watches for stateless, single-writer continuous assignments
    under IEEE 1800 10.3.2. Sparse handle provenance bounds every RHS load;
    dense must-definition analysis proves the store executes before suspension.
    Dynamic selections retain their entire static parent range. Port-copy
    cohorts retain their existing watches.

    An always_comb or always_latch procedure waits for all that its text reads,
    also in branches that are never taken, and for the longest static prefix of
    a select (IEEE 1800 9.2.2.2.1, 11.5.3). Where RedundantWakeupAnalysis
    proves that nothing can see an extra run, the wait leaves out bits that the
    remaining body cannot read. The same holds for a continuous assignment with
    branches.

    A wait changes only if it covers all that the process reads. It keeps one
    watch for each watch that it had: the smallest view, one packed range or one
    aggregate, that has all needed bits. A change between them runs the process
    once more, which nothing can see. A watch for each part would instead cost a
    wakeup for each part when all change. Only where the design writes two parts
    and what is between them separately does each part get its own watch.
    Requires VPI off and closed, unambiguous storage bindings. Run before
    compute-graph construction, after executable simplification.
  }];
  let options = [Option<"vpi", "vpi", "std::string", "\"full\"",
                        "External observation/mutation contract">];
  let statistics = [Statistic<"numRefined", "refined",
                              "Continuous processes with narrower wakeups">,
                    Statistic<"numNarrowed", "narrowed",
                              "Processes that no longer wait for unread bits">];
  let dependentDialects = ["talos::sim::TalosSimulationDialect"];
}

def TalosSimThreadSuspensionPass
    : Pass<"talos-sim-thread-suspension", "talos::sim::SimFuncOp"> {
  let summary = "Thread promoted SSA state through suspension continuations";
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
    Runs MLIR sparse conditional constant propagation independently within
    isolated simulation code units and deterministically exchanges constants
    across direct calls, process spawns, and returns until reaching a fixed
    point.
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
    Continuous-assignment processes that drive adjacent, disjoint static
    slices of one plain strong wire (for example the per-bit assignments of a
    generate loop, IEEE 1800-2023 27.4) become one process with one driver of
    the combined slice (10.3.2, 4.7; per-bit resolution of one strong
    contribution is unchanged, 6.6.1), also on port-collapsed nets (23.3.3.7)
    unless a member reads a collapsed alias of the run. Within the merged
    process a member
    that reads a slice another member drives takes that member's value,
    unless VPI may deposit (38.34) or the design may force (10.6.2).
    Continuous assignments to adjacent slices of one variable (6.5) merge
    into one store, except under VPI mutation. Branching bodies, such as
    `?:` (11.4.11), are if-converted when every conditionally executed
    operation is pure and cannot trap or produce poison, so that evaluating
    the unchosen operand has no side effect or run-time error (11.3.5). The
    concatenated narrow slices become word operations when they are
    isomorphic bit lanes: contiguous reads, extracts or reads through one
    view, broadcasts, constants, bitwise operations, two-state bit selects,
    four-state `?:` lanes (as one per-bit logic.bitwise_mux) and transposed
    reductions, in words of at most 64 bits. Requires no extended VCD
    ($dumpports) and an unscheduled design.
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
           "External observation/mutation contract: off, read, or full">
  ];
}

def TalosSimForwardCopyProcessesPass
    : Pass<"talos-sim-forward-copy-processes", "talos::sim::SimDesignOp"> {
  let summary = "Substitute single-driver continuous assignments into readers";
  let description = [{
    A pure continuous assignment (or port copy) to a net or design-lifetime
    variable with no other writer, no dynamic access and no observer of its
    own is evaluated by its
    readers instead (IEEE 1800 10.3.2, 4.9.1, 4.7, 4.3, 6.6.1,
    9.2.2.2.1, 9.4.2): reads become views of the operands or clones of the
    expression, waits watch the operands, and the assignment process becomes
    dead. A variable's copy must start unconditionally once during root
    initialization; reads during initialization keep its declaration default.
    Safe, fixed-root short-circuit expression arms are normalized to selects
    within the existing expression-cloning budget, preserving X/Z and leaving
    effects conditional. Unknown aliases and final observers retain any
    potentially observed root. The operands must be transient-free (each
    blocking writer stores each bit at most once per activation; nonblocking
    writers publish at most once per NBA window, including across zero delays
    and event waits), or every affected reader
    must be a combinational reader whose extra evaluations have no visible
    effect, including any transients observed downstream (4.3). Expression
    waiters require the same proof, since an operand can change without an
    event of the expression (9.4.2). Cycles of transient-producing readers
    cannot establish that proof. Complete disjoint strong partitions also
    forward two-state packed values, using unsigned packed bit positions
    (6.6.1, 11.4.12, 11.8.1).

    A separate final-report proof can discard a deferred assertion's report
    effects when its predicate passes for every settled two-state value.
    Only complete exclusive undelayed continuous equations are expanded;
    arbitrary cutpoints and bounded exhaustive evaluation overapproximate
    their inputs. The original predicate reads must refresh on resumption
    and be covered by the original change wait. Canonical private queue
    flushing and a Postponed callback gate ensure every transient failure
    flushes before reporting (16.4-16.4.2). Talos's non-suspending activation
    segments run atomically (an allowed event granularity under 4.6-4.7), so
    the monitor rearms its wait before another activation publishes a change.
    Captured argument evaluation must
    be effect-free. This does not substitute a settled equation for an Active
    load; other reports and existing flushes remain. Unknown mutation,
    observation or control effects retain the existing report path.
    With an explicit closed-model contract, an inductive never-Z proof checks
    actual variable defaults and every publication, including delayed NBA
    payloads and partial writes. Disjoint casez labels can then lose their
    multiple-match check while retaining X, no-match checks and all possible
    Z paths (6.8, 7.2.2, 7.4.5/Table 7-1, 12.5.1, 12.5.3). Nets and external inputs
    remain conservative. Both report proofs require a closed model: all host
    mutation must be inventoried by the executable compilation. The pass leaves
    designs with frozen compute graphs, plans, effect summaries, fragment ABIs
    or native frame certificates unchanged, including copy CFG normalization.
    Requires VPI off.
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
           "All model mutation is represented in the design (closed executable)">,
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
  let summary = "Resolve exact and monomorphic managed-class dispatches";
  let description = [{
    Tracks exact non-null dynamic classes through allocation, checked casts,
    and shallow copies, and computes closed-world monomorphic targets for
    final or non-overridden hierarchies. Virtual function calls with a uniquely
    resolved effective method are rewritten to ordinary simulation calls so
    standard call-graph optimization and inlining can see them. Potentially
    null receivers retain virtual dispatch on a guarded null path. Existing
    direct class calls are normalized to the same call representation.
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
  let summary = "Remove VPI inventory when no design database can read it";
  let description = [{
    Erases the relation and definition records of the VPI object model, and the
    expression and definition-member declarations that only they name.
    Only the serialized design database reads them. Run this only without a VPI
    profile; a waveform dump in the design keeps the inventory.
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
    Solves argument liveness across direct call and spawn boundaries, then
    removes dead private captures and formals from functions, processes, and
    all of their invocation sites. Context arguments and externally observable
    or otherwise opaque ABIs are retained conservatively.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
  let options = [
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit developer remarks for conservatively pinned ABIs">
  ];
}

def TalosSimEliminateDeadBoundariesPass
    : Pass<"talos-sim-eliminate-dead-boundaries",
           "talos::sim::SimDesignOp"> {
  let summary = "Remove dead private simulation function boundaries and calls";
  let description = [{
    Solves whole-design demand across direct function arguments, results,
    calls, returns, and process spawns. Dead private ABI positions are removed
    in lockstep at every boundary, and calls to discardable zero-time
    functions are erased when none of their results are demanded. Context
    arguments and externally observable or otherwise opaque ABIs are retained
    conservatively.
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect"
  ];
  let options = [
    Option<"missedRemarks", "missed-remarks", "bool", "false",
           "Emit developer remarks for conservatively pinned ABIs">
  ];
}

def TalosSimInlinePass
    : Pass<"talos-sim-inline", "talos::sim::SimDesignOp"> {
  let summary = "Propagate control and inline profitable zero-time calls";
  let description = [{
    Uses MLIR's SCC inliner for CFG/SSA transformation while Talos owns
    simulation legality, specialization profitability, hierarchy retention,
    growth budgets, and deterministic optimization-level presets. Calls that
    transitively carry process control are mandatory at every optimization
    level; ordinary calls remain subject to the selected profitability preset.
    With `synchronous-tasks`, an enable of a task that never suspends becomes
    a call of a function copy of the task first (IEEE 1800-2023 13.3).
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

#endif
