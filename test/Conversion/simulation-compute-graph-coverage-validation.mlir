// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Both checks can load a handle before the first sample or the first
// deferred assignment (IEEE 1800-2023 19.3, 19.7.1, 10.4.2).
!ctx = !simulation.context
!str = !simulation.string
!cg = !simulation.covergroup_handle<@cg>
module {
  simulation.design @validate {
    simulation.scope.decl 0
    simulation.covergroup.decl @cg schema 1
    simulation.storage.decl 0 in 0 : !cg design
    simulation.storage.decl 1 in 0 : !str design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"

    // CHECK: function = @root, block = 0,
    // CHECK-SAME: effects = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: deferred = false, trigger = none>
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: deferred = false, trigger = none>]
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %g = simulation.context.storage %ctx[0] : !simulation.ref<!cg>
      %ref = simulation.argument_ref.from_ref %g : !simulation.ref<!cg> -> !simulation.argument_ref<!cg>
      %inst = simulation.covergroup.create %ctx from @cg payloads[%ref] argument_count 1 formal_ids [7] expression_ids [] : (!simulation.argument_ref<!cg>) -> !cg
      %s = simulation.context.storage %ctx[1] : !simulation.ref<!str>
      %field = simulation.argument_ref.from_ref %s : !simulation.ref<!str> -> !simulation.argument_ref<!str>
      %zero = arith.constant 0 : i64
      %path = simulation.covergroup.type_option_reference %ctx, %field type 1 item 0 option comment mask %zero index %zero character false : !ctx, !simulation.argument_ref<!str> -> !simulation.reference_path<!str>
      simulation.return
    }
  }
}
