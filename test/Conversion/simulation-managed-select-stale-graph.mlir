// RUN: talos-opt %s --verify-diagnostics --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),prepare-native-schedule-inputs)'
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-expand-managed-selects,talos-sim-build-compute-graph),prepare-native-schedule-inputs)' -o /dev/null

// The graph names the blocks of a process by position. A string select that is
// still there after the graph was derived splits a block, and each later wait
// would get the rank and the effects of the block before it. That is refused.
// Selects expanded before the graph is derived are not.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 1 : i32
} {
  simulation.design @late {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "choose"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @choose(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    // expected-error @below {{the compute graph no longer names the blocks of this process: a pass changed them after the graph was derived}}
    simulation.func @choose(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %s = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %n = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      cf.br ^wait
    ^wait:
      simulation.suspend.change %s to ^body : !simulation.ref<i1>
    ^body:
      %test = simulation.ref.load %s : !simulation.ref<i1> -> i1
      %a = simulation.string.literal "a"
      %b = simulation.string.literal "bcd"
      %text = arith.select %test, %a, %b : !simulation.string
      %size = simulation.string.length %text : (!simulation.string) -> i64
      %length = arith.trunci %size : i64 to i32
      simulation.ref.store %length to %n : i32, !simulation.ref<i32>
      simulation.suspend.change %n to ^wait : !simulation.ref<i32>
    }
  }
}
