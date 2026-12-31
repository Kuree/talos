// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The guard is read at the NBA update. The delayed output can also
// change at a later Active delivery (4.9.4, 30.5.3).
// CHECK: simulation.func private @writer
// CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1,
// CHECK-SAME: effect = write, resource = storage, target = descriptor, descriptor = 2, {{[^>]*}}deferred = true
// CHECK-SAME: effect = nba, resource = storage, target = descriptor, descriptor = 2,

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module {
  simulation.design @paths {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "writer"
    simulation.code_unit.decl 3 in 0 observer hierarchy "guard"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !ref
      %g = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %c = simulation.observer.bind @guard values(%g : !ref) captures 1 : !simulation.observer<i1>
      simulation.timing_path.procedural.register %ctx, %y cond %c : !simulation.observer<i1> inputs(%a) site 1 <{
        condition_group = 0 : i32, condition_kind = 1 : i32,
        delays = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        edge_identifier = 0 : i32, edge_sensitive = false, full = false,
        input_lows = array<i64: 0>, input_lsbs = array<i64: 0>,
        input_widths = array<i64: 1>, output_low = 0 : i64,
        output_root_width = 1 : i64, output_width = 1 : i64,
        pulse_error = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>,
        pulse_reject = array<i64: 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4>
      }> : !ref, !ref
      %p = simulation.spawn @writer(%ctx, %y) : !ctx, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @writer(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %one = arith.constant true
      simulation.ref.store_procedural_path %one to %y site 1 nonblocking = true : !ref, i1
      simulation.return
    }
    simulation.func private @guard(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %g: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %g : !ref -> i1
      simulation.return %v : i1
    }
  }
}
