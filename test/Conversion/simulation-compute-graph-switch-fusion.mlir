// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true},talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-compute-fragments{body-fusion=true}))' | FileCheck %s --check-prefix=PLAN
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-fuse-clocked-kernels))' -o /dev/null 2>&1 | FileCheck %s --check-prefix=CLOCK

// Data flows from 0 through a MOS to 1 and then to 2 and 3. The control can
// wake the reader of 1, but this path has no feedback (4.9.1, 28.7).
// The second channel feeds a parallel chain from the same source.
// Group across chains so no body watches its own intermediate result.
// CLOCK: talos clocked kernel: skipped design: no always processes
// PLAN: simulation.design @switch_path
// PLAN-SAME: id = [[COPY:[0-9]+]], function = @copy, block = 1
// PLAN-SAME: id = [[LOAD:[0-9]+]], function = @load, block = 1
// PLAN-SAME: id = [[OTHER:[0-9]+]], function = @other, block = 1
// PLAN-SAME: id = [[TAIL:[0-9]+]], function = @tail, block = 1
// PLAN-SAME: #schedule.fusion<id = 0, fragments = [{{ *}}[[LOAD]], [[OTHER]]{{ *}}]>
// PLAN-SAME: #schedule.fusion<id = 1, fragments = [{{ *}}[[COPY]], [[TAIL]]{{ *}}]>
// PLAN-NOT: #schedule.fusion
// PLAN: simulation.func @root(
// CHECK: kind = sensitivity, resource = <effect = watch, resource = net, target = descriptor, descriptor = 1,
// CHECK-NOT: schedule = convergence
// CHECK: simulation.func @root(
!ctx = !simulation.context
!bit = !simulation.logic<1>
!drv = !simulation.driver<!bit>
!ref = !simulation.ref<!bit>
!net = !simulation.net<!bit>
module attributes {native.debug_timing} {
  simulation.design @switch_path {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.net.decl 0 in 0 : !bit design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design
    simulation.net.decl 3 in 0 : !bit design
    simulation.net.decl 4 in 0 : !bit design
    simulation.net.decl 5 in 0 : !bit design
    simulation.net.decl 6 in 0 : !bit design
    simulation.driver.decl 0 in 0 drives 0 : !bit design
    simulation.driver.decl 1 in 0 drives 2 : !bit design
    simulation.driver.decl 2 in 0 drives 3 : !bit design
    simulation.driver.decl 3 in 0 drives 5 : !bit design
    simulation.driver.decl 4 in 0 drives 6 : !bit design
    simulation.net.pass.decl 1 in 0 4[0] to 0[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.net.pass.decl 0 in 0 1[0] to 0[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "data"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "load"
    simulation.code_unit.decl 4 in 0 initial hierarchy "enable"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "copy"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "other"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "tail"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %d = simulation.context.driver %ctx[0] : !drv
      %n = simulation.context.net %ctx[1] : !net
      %out = simulation.context.driver %ctx[1] : !drv
      %mid = simulation.context.net %ctx[2] : !net
      %end = simulation.context.driver %ctx[2] : !drv
      %n2 = simulation.context.net %ctx[4] : !net
      %out2 = simulation.context.driver %ctx[3] : !drv
      %mid2 = simulation.context.net %ctx[5] : !net
      %end2 = simulation.context.driver %ctx[4] : !drv
      %a = simulation.spawn @data(%ctx, %in, %d) : !ctx, !ref, !drv -> !simulation.process
      %b = simulation.spawn @load(%ctx, %n, %out) : !ctx, !net, !drv -> !simulation.process
      %e = simulation.spawn @other(%ctx, %n2, %out2) : !ctx, !net, !drv -> !simulation.process
      %f = simulation.spawn @tail(%ctx, %mid2, %end2) : !ctx, !net, !drv -> !simulation.process
      %c = simulation.spawn @enable(%ctx) : !ctx -> !simulation.process
      %d2 = simulation.spawn @copy(%ctx, %mid, %end) : !ctx, !net, !drv -> !simulation.process
      simulation.return
    }
    simulation.func private @data(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %in: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %d: !drv {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      cf.br ^body
    ^body:
      %v = simulation.ref.load %in : !ref -> !bit
      simulation.driver.drive %d = %v : !drv, !bit
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func private @load(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %in: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %d: !drv {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      cf.br ^body
    ^body:
      %v = simulation.net.read %in : !net -> !bit
      simulation.driver.drive %d = %v : !drv, !bit
      simulation.suspend.change %in to ^body : !net
    }
    simulation.func private @copy(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %in: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 2 : i64}, %d: !drv {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 5 : i64, entry_kind = 7 : i32}> {
      cf.br ^body
    ^body:
      %v = simulation.net.read %in : !net -> !bit
      simulation.driver.drive %d = %v : !drv, !bit
      simulation.suspend.change %in to ^body : !net
    }
    simulation.func private @other(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %in: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 4 : i64}, %d: !drv {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 6 : i64, entry_kind = 7 : i32}> {
      cf.br ^body
    ^body:
      %v = simulation.net.read %in : !net -> !bit
      simulation.driver.drive %d = %v : !drv, !bit
      simulation.suspend.change %in to ^body : !net
    }
    simulation.func private @tail(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %in: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 5 : i64}, %d: !drv {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 4 : i64}) <{code_unit_id = 7 : i64, entry_kind = 7 : i32}> {
      cf.br ^body
    ^body:
      %v = simulation.net.read %in : !net -> !bit
      simulation.driver.drive %d = %v : !drv, !bit
      simulation.suspend.change %in to ^body : !net
    }
    simulation.func @enable(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %one = simulation.logic.constant true, false : !bit
      simulation.net.pass.control 0 = %one : !bit
      simulation.net.pass.control 1 = %one : !bit
      simulation.return
    }
  }
}
