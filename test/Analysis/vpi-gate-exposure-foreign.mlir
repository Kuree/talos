// RUN: talos-opt %s --test-talos-vpi-gate-exposure -verify-diagnostics -o /dev/null 2>&1 | FileCheck %s

// A gate whose evaluation can run foreign code keeps delay cells (Prepare),
// so no foreign code runs before a VPI delay site drive in one activation: a
// context import may call VPI (IEEE 1800-2023 35.5.3, lrm-2023.txt:64300), as
// may a user-defined system task's calltf (36.8.3, lrm-2023.txt:65055).
// Breaking that invariant is an internal error. A noncontext import touches
// only its actual arguments (lrm-2023.txt:64297), so it may precede one.
// CHECK: @noncontext: none
// Foreign code after the last site drive of an activation is not such code:
// a put it makes moves the body to bytecode before its next activation.
// CHECK: @later: none
module {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.code_unit.decl 1 in 0 continuous hierarchy "context"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "systf"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "noncontext"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "later"
    simulation.vpi_call.decl @probe id 1 in 2 scope 0 type 57 name "$probe" <{user_task_slot = 0 : i32}>

    simulation.func private @context(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 1 : i64, entry_kind = 7 : i32}> {
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      // expected-error @below {{internal error: foreign code may run before a VPI delay site drive in one activation}}
      %s = simulation.dpi.call "put" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "gate.sv", source_line = 1 : i32}> : () -> !runtime.status
      %c = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }

    simulation.func private @systf(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      // expected-error @below {{internal error: foreign code may run before a VPI delay site drive in one activation}}
      simulation.vpi.user_system_task %ctx slot 0
      %c = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }

    simulation.func private @noncontext(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %s = simulation.dpi.call "poll" id 2 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = false, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "gate.sv", source_line = 2 : i32}> : () -> !runtime.status
      %c = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }

    simulation.func private @later(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 4 : i64, entry_kind = 7 : i32}> {
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %s = simulation.dpi.call "put" id 1 scope 0 context %ctx : !simulation.context() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "gate.sv", source_line = 3 : i32}> : () -> !runtime.status
      simulation.return
    }
  }
}
