// RUN: talos-opt %s --talos-sim-resolve-caller-regions | FileCheck %s

module {
  simulation.design @regions {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "design"
    simulation.code_unit.decl 2 in 0 initial hierarchy "program"
    simulation.code_unit.decl 3 in 0 task hierarchy "driver"
    simulation.code_unit.decl 4 in 0 task hierarchy "shared"
    simulation.code_unit.decl 5 in 0 task hierarchy "exported"
    simulation.func @design_thread(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %status = simulation.dpi.call "enter" id 1 scope 0 context %ctx : !simulation.context()
          <{abi_signature = [], is_context = true, is_pure = false, is_task = true,
            source_column = 1 : i32, source_file = "test.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.task.call @shared(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    simulation.func @program_thread(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, domain = 1 : i32, home_region = 10 : i32}> {
      %status = simulation.dpi.call "enter" id 1 scope 0 context %ctx : !simulation.context()
          <{abi_signature = [], is_context = true, is_pure = false, is_task = true,
            source_column = 1 : i32, source_file = "test.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.task.call @driver(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @driver(
    // CHECK-SAME: home_region = 10 : i32
    simulation.func private @driver(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 12 : i32}> {
      // CHECK: simulation.task.call @shared.__reactive(
      simulation.task.call @shared(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @shared(
    // CHECK-SAME: home_region = 2
    simulation.func private @shared(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 12 : i32}> {
      %dest = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %one = arith.constant true
      simulation.nba.enqueue %one to %dest : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @shared.__reactive(
    // CHECK-SAME: home_region = 10
    // CHECK: simulation.nba.enqueue
    // An opaque export still has real callers in both regions.
    // CHECK-LABEL: simulation.func @exported(
    // CHECK-SAME: schedule.inherit_home
    simulation.func @exported(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 5 : i64, entry_kind = 12 : i32}> attributes {dpi.export, dpi.export_id = 2 : i32, dpi.scope_id = 0 : i64, dpi.c_identifier = "exported", dpi.abi_signature = []} {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %one = arith.constant true
      simulation.nba.enqueue %one to %q : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}
