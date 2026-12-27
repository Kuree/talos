// RUN: talos-opt %s --test-talos-wait-stability -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 6.21. Two launches of @leaf carry frame cells through
// @outer and a block argument. One static actual defeats the same proof
// for @mixed, even with the automatic capture marker.
// CHECK-DAG: @outer argument 1 automatic
// CHECK-DAG: @leaf argument 1 automatic
// CHECK-DAG: @mixed argument 1 unknown

!box = !simulation.class_handle<@Box>
!cell = !simulation.ref<!box>
module {
  simulation.design @captures {
    simulation.scope.decl 0
    simulation.class.decl @Box id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.storage.decl 0 in 0 : !box design hierarchy "fixed"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "launch"
    simulation.code_unit.decl 3 in 0 fork hierarchy "outer"
    simulation.code_unit.decl 4 in 0 fork hierarchy "leaf"
    simulation.code_unit.decl 5 in 0 fork hierarchy "mixed"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.spawn @launch(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @launch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %null = simulation.class.null : !box
      %local = simulation.ref.alloc %null : !box -> !cell
      %fixed = simulation.context.storage %ctx[0] : !cell
      %a = simulation.spawn @outer(%ctx, %local) : !simulation.context, !cell -> !simulation.process
      %b = simulation.spawn @mixed(%ctx, %fixed) : !simulation.context, !cell -> !simulation.process
      %c = simulation.spawn @leaf(%ctx, %local) : !simulation.context, !cell -> !simulation.process
      simulation.return
    }
    simulation.func private @outer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !cell {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 3 : i64}> {
      cf.br ^launch(%b : !cell)
    ^launch(%cell: !cell):
      %a = simulation.spawn @leaf(%ctx, %cell) : !simulation.context, !cell -> !simulation.process
      %c = simulation.spawn @mixed(%ctx, %cell) : !simulation.context, !cell -> !simulation.process
      simulation.return
    }
    simulation.func private @leaf(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !cell {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 4 : i64}> {
      simulation.return
    }
    simulation.func private @mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %b: !cell {simulation.automatic_reference_capture, simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 5 : i64}> {
      simulation.return
    }
  }
}
