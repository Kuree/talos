// RUN: talos-opt %s --talos-sim-private-argument-copies | FileCheck %s

// The observer watches the original queue before copying the static argument.
!u = !simulation.unpacked_union<fields = [
  #simulation.field<name = "n", type = f64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "q", type = !simulation.queue<i32, 0>, ordinal = 1, packedOffset = 0>
], isTagged = true>

module {
  simulation.design @monitor {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !u static hierarchy "top.f.u" {simulation.subroutine_storage}
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.code_unit.decl 2 in 0 fork hierarchy "top.monitor"
    simulation.code_unit.decl 3 in 0 observer hierarchy "top.obs"
    simulation.func private @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> !u
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}>
        attributes {simulation.static_arguments = array<i64: 0>} {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<!u>
      %v = simulation.ref.load %x : !simulation.ref<!u> -> !u
      simulation.ref.store %v to %x : !u, !simulation.ref<!u>
      simulation.return %v : !u
    }
    simulation.func private @obs(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1
        <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
      %true = arith.constant true
      simulation.return %true : i1
    }
    // CHECK-LABEL: simulation.func @monitor(
    // CHECK: %[[Q:.+]] = simulation.union.extract {{.*}}[1]
    // CHECK: simulation.managed.watch container_size %[[Q]]
    // CHECK: simulation.observer.managed_read
    // CHECK: simulation.container.clone
    simulation.func @monitor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 13 : i32, home_region = 16 : i32}>
        attributes {simulation.persistent_monitor} {
      cf.br ^dispatch
    ^dispatch:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^body, ^done
    ^body:
      simulation.observer.reads_begin %ctx
      %v = simulation.call @f(%ctx) : (!simulation.context) -> !u
      %false = arith.constant false
      %null = simulation.managed.watch.null
      %obs = simulation.observer.bind @obs values(%null : !simulation.managed_watch) captures 0 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^dispatch <{resume_region = 16 : i32}> : !simulation.observer<i1>, i1
    ^done:
      simulation.return
    }
  }
}
