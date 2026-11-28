// RUN: talos-opt %s -o /dev/null \
// RUN:   --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-native-aot-analysis)' \
// RUN:   2>&1 | FileCheck %s

// IEEE 1800-2023 16.4.1: a pending deferred report matures in the Observed
// region and runs its action block in the Reactive region. Its evaluator is a
// runtime process, and so is the action block it starts: neither start is a
// boundary of the plan, which keeps the reporting always_comb native.
// CHECK-LABEL: native-aot eligible=true fully=true
// CHECK-NOT: bytecode
// CHECK-NOT: reason
module {
  simulation.design @deferred_report_action {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "comb"
    simulation.code_unit.decl 3 in 0 fork hierarchy "report"
    simulation.code_unit.decl 4 in 0 fork hierarchy "action"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 1 : i64, entry_kind = 0 : i32} {
      %p = simulation.spawn @comb(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @comb(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 2 : i64, entry_kind = 4 : i32} {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %epoch = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %one = arith.constant 1 : i32
      cf.br ^body
    ^body:
      %value = simulation.ref.load %in : !simulation.ref<i1> -> i1
      simulation.ref.store %value to %out : i1, !simulation.ref<i1>
      %ticket = simulation.assert.deferred_enqueue 7 {simulation.deferred_epoch_storage = 2 : i64}
      %was = simulation.ref.load %epoch : !simulation.ref<i32> -> i32
      %armed = arith.ori %was, %one : i32
      simulation.ref.store %armed to %epoch : i32, !simulation.ref<i32>
      %reporter = simulation.spawn @report(%ctx, %ticket, %armed) : !simulation.context, i64, i32 -> !simulation.process
      simulation.suspend.change %in to ^body : !simulation.ref<i1>
    }
    simulation.func private @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ticket: i64 {simulation.capture_kind = 1 : i32}, %captured: i32 {simulation.capture_kind = 1 : i32}) attributes {code_unit_id = 3 : i64, entry_kind = 13 : i32, home_region = 8 : i32} {
      %epoch = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %mature = simulation.assert.deferred_mature %ticket : i64
      %current = simulation.ref.load %epoch : !simulation.ref<i32> -> i32
      %same = arith.cmpi eq, %current, %captured : i32
      %valid = arith.andi %mature, %same : i1
      cf.cond_br %valid, ^report, ^done
    ^report:
      %action = simulation.spawn @action(%ctx) : !simulation.context -> !simulation.process
      cf.br ^done
    ^done:
      simulation.return
    }
    simulation.func private @action(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {code_unit_id = 4 : i64, entry_kind = 13 : i32, home_region = 10 : i32} {
      %text = simulation.bytes.constant "deferred report"
      %stdout = arith.constant -2147483647 : i32
      simulation.display %ctx to %stdout(%text) newline = true radix = <decimal> flags = [0] {scope = "action"} : !simulation.bytes
      simulation.return
    }
  }
}
