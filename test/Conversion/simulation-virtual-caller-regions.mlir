// RUN: talos-opt %s --allow-unregistered-dialect --talos-sim-resolve-caller-regions | FileCheck %s

module {
  simulation.design @regions {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "design_driver"
    simulation.code_unit.decl 2 in 0 initial hierarchy "design_report"
    simulation.code_unit.decl 3 in 0 initial hierarchy "program_report"
    simulation.code_unit.decl 4 in 0 task hierarchy "drive"
    simulation.code_unit.decl 5 in 0 task hierarchy "report"
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @put of @Base slot 0 signature_id 7 implemented_by @drive :
      (!simulation.context, !simulation.class_handle<@Base>) -> ()
      <{is_final = false, is_pure = false, is_static = false, is_task = true, is_virtual = true}>
    simulation.class.method @message of @Base slot 1 signature_id 7 implemented_by @report :
      (!simulation.context, !simulation.class_handle<@Base>) -> ()
      <{is_final = false, is_pure = false, is_static = false, is_task = true, is_virtual = true}>
    simulation.func @design_driver(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      simulation.class.virtual_task_call %obj[@put] slot 0 signature_id 7 () arguments 0 to ^done :
        (!simulation.class_handle<@Base>) -> ()
    ^done:
      simulation.return
    }
    simulation.func @design_report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      simulation.class.virtual_task_call %obj[@message] slot 1 signature_id 7 () arguments 0 to ^done :
        (!simulation.class_handle<@Base>) -> ()
    ^done:
      simulation.return
    }
    simulation.func @program_report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 10 : i32, domain = 1 : i32}> {
      simulation.class.virtual_task_call %obj[@message] slot 1 signature_id 7 () arguments 0 to ^done :
        (!simulation.class_handle<@Base>) -> ()
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @drive(
    // CHECK-SAME: home_region = 2 : i32
    // CHECK-NOT: schedule.inherit_home
    simulation.func private @drive(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 4 : i64, entry_kind = 12 : i32}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %v = arith.constant true
      simulation.nba.enqueue %v to %q : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @report(
    // CHECK-SAME: schedule.inherit_home
    simulation.func private @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %obj: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 5 : i64, entry_kind = 12 : i32}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %v = arith.constant true
      simulation.nba.enqueue %v to %q : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
  // An extension with no call or effect contract may enable any subroutine.
  simulation.design @opaque {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 initial hierarchy "design"
    simulation.code_unit.decl 2 in 0 initial hierarchy "program"
    simulation.code_unit.decl 3 in 0 task hierarchy "put"
    simulation.func @design(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      simulation.task.call @put(%ctx) arguments 1 to ^done : !simulation.context
    ^done:
      simulation.return
    }
    simulation.func @program(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32, domain = 1 : i32, home_region = 10 : i32}> {
      "extension.enable"() : () -> ()
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @put(
    // CHECK-SAME: schedule.inherit_home
    simulation.func private @put(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 12 : i32}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %v = arith.constant true
      simulation.nba.enqueue %v to %q : (i1, !simulation.ref<i1>) -> ()
      simulation.return
    }
  }
}
