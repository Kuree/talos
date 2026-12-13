// RUN: talos-opt %s --talos-sim-resolve-caller-regions | FileCheck %s --implicit-check-not=schedule.inherit_home

module {
  simulation.design @active_only {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "active_only.start"
    simulation.code_unit.decl 2 in 0 task hierarchy "active_only.export"
    simulation.code_unit.decl 3 in 0 initial hierarchy "idle_program"
    simulation.func @idle(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, domain = 1 : i32, home_region = 10 : i32}> {
      simulation.return
    }
    simulation.func @start(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      simulation.task.call @exported(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func @exported(
    // CHECK-SAME: home_region = 2
    simulation.func @exported(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 12 : i32}> attributes {dpi.export, dpi.export_id = 2 : i32, dpi.scope_id = 0 : i64, dpi.c_identifier = "exported", dpi.abi_signature = []} {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}
