// RUN: talos-opt %s --talos-sim-prune-assigned-containers | FileCheck %s

// A copy keeps the array that it replaces only where a process waits for the
// contents of that array (IEEE 1800-2023 9.4.2).

module {
  // CHECK-LABEL: simulation.design @no_wait
  // CHECK: %[[NEW:.+]] = simulation.ref.load %arg2
  // CHECK-NEXT: simulation.container.clone %[[NEW]] :
  simulation.design @no_wait {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design hierarchy "top.q"
    simulation.storage.decl 1 in 0 : !simulation.queue<i32, 0> design hierarchy "top.r"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.assign"
    simulation.func private @assign(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %r: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %new = simulation.ref.load %r : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %old = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %copy = simulation.container.clone %new, %old : (!simulation.queue<i32, 0>, !simulation.queue<i32, 0>) -> !simulation.queue<i32, 0>
      simulation.ref.store %copy to %q : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      simulation.return
    }
  }

  // CHECK-LABEL: simulation.design @waits
  // CHECK: %[[OLD:.+]] = simulation.ref.load %arg1
  // CHECK-NEXT: simulation.container.clone %{{.+}}, %[[OLD]] :
  simulation.design @waits {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design hierarchy "top.q"
    simulation.storage.decl 1 in 0 : !simulation.queue<i32, 0> design hierarchy "top.r"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.assign"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.wait"
    simulation.func private @assign(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %r: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %new = simulation.ref.load %r : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %old = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %copy = simulation.container.clone %new, %old : (!simulation.queue<i32, 0>, !simulation.queue<i32, 0>) -> !simulation.queue<i32, 0>
      simulation.ref.store %copy to %q : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      simulation.return
    }
    simulation.func private @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      cf.br ^loop
    ^loop:
      %array = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %watch = simulation.managed.watch container_size %array : !simulation.queue<i32, 0>
      simulation.suspend.any %q, %watch edges [0, 0] to ^loop : !simulation.ref<!simulation.queue<i32, 0>>, !simulation.managed_watch
    }
  }

  // CHECK-LABEL: simulation.design @waits_owner_ref
  // CHECK: %[[OLD:.+]] = simulation.ref.load %arg1
  // CHECK-NEXT: simulation.container.clone %{{.+}}, %[[OLD]] :
  simulation.design @waits_owner_ref {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design hierarchy "top.q"
    simulation.storage.decl 1 in 0 : !simulation.queue<i32, 0> design hierarchy "top.r"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.assign"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.wait"
    simulation.func private @assign(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %r: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %new = simulation.ref.load %r : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %old = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %copy = simulation.container.clone %new, %old : (!simulation.queue<i32, 0>, !simulation.queue<i32, 0>) -> !simulation.queue<i32, 0>
      simulation.ref.store %copy to %q : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      simulation.return
    }
    simulation.func private @wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      cf.br ^loop
    ^loop:
      simulation.suspend.change %q to ^loop : !simulation.ref<!simulation.queue<i32, 0>>
    }
  }

  // The variable takes over an array that nothing else uses (`owned`).
  // CHECK-LABEL: simulation.design @owned_no_wait
  // CHECK: %[[NEW:.+]] = simulation.container.create
  // CHECK-NEXT: simulation.ref.store %[[NEW]] to %arg1
  simulation.design @owned_no_wait {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design hierarchy "top.q"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.assign"
    simulation.func private @assign(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !simulation.ref<!simulation.queue<i32, 0>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %size = arith.constant 0 : i64
      %new = simulation.container.create %size <{
        type_id = 1 : i64, element_kind = #simulation.element_kind<bits>,
        element_flags = #simulation.element_flags<none>, value_size = 4 : i64,
        alignment = 4 : i64, bit_width = 32 : i64,
        trace_offsets = array<i64>, trace_kinds = array<i32>,
        container_kind = #simulation.container_kind<queue>, bound = -1 : i64
      }> : (i64) -> !simulation.queue<i32, 0>
      %old = simulation.ref.load %q : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      %copy = simulation.container.clone %new, %old <{owned}> : (!simulation.queue<i32, 0>, !simulation.queue<i32, 0>) -> !simulation.queue<i32, 0>
      simulation.ref.store %copy to %q : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      simulation.return
    }
  }
}
