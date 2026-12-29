// RUN: talos-opt %s --talos-sim-prune-assigned-containers | FileCheck %s

// IEEE 1800-2023 9.4.2. A wait on one queue does not observe an assignment
// to a different queue of the same type, including another array element.
!q = !simulation.queue<i32, 0>
!pair = !simulation.unpacked_array<0 : 1 x !q>
!ref = !simulation.ref<!q>
!array = !simulation.ref<!pair>
!ctx = !simulation.context

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !pair design hierarchy "top.q"
    simulation.storage.decl 1 in 0 : !q design hierarchy "top.r"
    simulation.storage.decl 2 in 0 : !pair design hierarchy "top.other"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.read"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.write"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.alias"

    simulation.func @root(%c: !ctx {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %a = simulation.context.storage %c[0] : !array
      %r = simulation.context.storage %c[1] : !ref
      %p = simulation.spawn @read(%c, %a) : !ctx, !array -> !simulation.process
      %s = simulation.spawn @write(%c, %a, %r) : !ctx, !array, !ref -> !simulation.process
      %t = simulation.spawn @alias(%c, %a) : !ctx, !array -> !simulation.process
      simulation.return
    }

    simulation.func private @read(%c: !ctx {simulation.capture_kind = 0 : i32},
        %a: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      cf.br ^wait
    ^wait:
      %q = simulation.ref.subelement %a[[1]] : !array -> !ref
      %v = simulation.ref.load %q : !ref -> !q
      %w = simulation.managed.watch container_size %v : !q
      simulation.suspend.any %q, %w edges [0, 0] to ^wait : !ref, !simulation.managed_watch
    }

    // CHECK-LABEL: simulation.func private @write(
    // CHECK: %[[V:.+]] = simulation.ref.load %arg2
    // CHECK-NEXT: simulation.container.clone %[[V]] :
    // CHECK: %[[OLD:.+]] = simulation.ref.load
    // CHECK-NEXT: simulation.container.clone %[[V]], %[[OLD]] :
    // CHECK: simulation.container.clone %[[V]] :
    simulation.func private @write(%c: !ctx {simulation.capture_kind = 0 : i32},
        %a: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %first = simulation.ref.subelement %a[[0]] : !array -> !ref
      %second = simulation.ref.subelement %a[[1]] : !array -> !ref
      %v = simulation.ref.load %r : !ref -> !q
      %x = simulation.ref.load %first : !ref -> !q
      %y = simulation.container.clone %v, %x : (!q, !q) -> !q
      simulation.ref.store %y to %first : !q, !ref
      %z = simulation.ref.load %second : !ref -> !q
      %t = simulation.container.clone %v, %z : (!q, !q) -> !q
      simulation.ref.store %t to %second : !q, !ref
      %u = simulation.container.clone %v, %v : (!q, !q) -> !q
      simulation.ref.store %u to %r : !q, !ref
      simulation.return
    }

    // The spawn supplies q even though the capture names other.
    // CHECK-LABEL: simulation.func private @alias(
    // CHECK: %[[A:.+]] = simulation.ref.load
    // CHECK-NEXT: simulation.container.clone %[[A]], %[[A]] :
    simulation.func private @alias(%c: !ctx {simulation.capture_kind = 0 : i32},
        %a: !array {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      %q = simulation.ref.subelement %a[[1]] : !array -> !ref
      %v = simulation.ref.load %q : !ref -> !q
      %copy = simulation.container.clone %v, %v : (!q, !q) -> !q
      simulation.ref.store %copy to %q : !q, !ref
      simulation.return
    }
  }
}
