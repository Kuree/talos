// RUN: talos-opt %s --schedule-optimize-native-words 2>&1 | FileCheck %s

// Trying to predicate the live loop simplifies the whole disposable body.
// Its other loop loses its entry before the identity add folds. The scalar
// destination prevents widening, so the original store must survive.
// CHECK: talos native word regions: formed=0 predication-candidates=1
// CHECK-LABEL: simulation.func @word(
// CHECK: simulation.ref.store
// CHECK: simulation.return
module attributes {native.debug_timing} {
  simulation.design @test <{
    compute_graph = #schedule.graph<version = 1, vpi = off, workers = 1,
      nodes = [], edges = [], regions = [
        #schedule.region<kind = active, groups = []>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>]>
  }> attributes {
    schedule.nba.transient_observable = array<i64>,
    schedule.nba.private_influence = array<i64: 0>
  } {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 function hierarchy "word"
    simulation.func @word(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> attributes {schedule.eval.raw_captures} {
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %limit = arith.constant 8 : i32
      %never = arith.constant false
      cf.br ^test
    ^dead(%i: i32):
      %again = arith.cmpi slt, %i, %limit : i32
      cf.cond_br %again, ^body, ^start
    ^body:
      %same = arith.addi %i, %zero : i32
      cf.br ^dead(%same : i32)
    ^test:
      cf.cond_br %never, ^dead(%zero : i32), ^start
    ^start:
      cf.br ^loop(%zero : i32)
    ^loop(%j: i32):
      %more = arith.cmpi ult, %j, %limit : i32
      cf.cond_br %more, ^choose, ^exit
    ^choose:
      %first = arith.cmpi eq, %j, %zero : i32
      cf.cond_br %first, ^write, ^step
    ^write:
      %set = arith.constant true
      simulation.ref.store %set to %out : i1, !simulation.ref<i1>
      cf.br ^step
    ^step:
      %next = arith.addi %j, %one : i32
      cf.br ^loop(%next : i32)
    ^exit:
      simulation.return
    }
  }
}
