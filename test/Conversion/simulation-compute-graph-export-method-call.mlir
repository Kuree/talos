// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The initial process calls C code that can enter the export. Its direct
// call closure cannot account for children started by virtual methods, so
// the export conservatively reports both directions of access.

module attributes {dpi.has_exports} {
  // CHECK: simulation.func @make(
  // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = unknown, target = unknown
  // CHECK-SAME: #schedule.effect<effect = write, resource = unknown, target = unknown
  simulation.design @method_call {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "initial"
    simulation.code_unit.decl 10 in 0 function hierarchy "make"
    simulation.code_unit.decl 11 in 0 function hierarchy "touch"
    simulation.code_unit.decl 20 in 0 function hierarchy "host" {
      dpi.abi_signature = [], dpi.c_identifier = "host", dpi.import,
      dpi.import_id = 200 : i32, dpi.logical_inputs = 0 : i32
    }
    simulation.class.decl @Node id 1 <{
      is_abstract = false, is_final = false, is_interface = false
    }>
    simulation.class.method @Node_touch of @Node slot 0 signature_id 7
        implemented_by @touch :
        (!simulation.context, !simulation.class_handle<@Node>) -> () <{
      is_final = false, is_pure = false, is_static = false, is_task = false,
      is_virtual = true
    }>

    simulation.func private @touch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@Node>
            {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 11 : i64, entry_kind = 8 : i32}> {
      simulation.return
    }

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %initial = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %status = simulation.dpi.call "host" id 200 scope 0
          context %ctx : !simulation.context() <{
            abi_signature = [], is_context = true, is_pure = false,
            is_task = false, source_column = 1 : i32,
            source_file = "top.sv", source_line = 1 : i32
          }> : () -> !runtime.status
      simulation.return
    }

    simulation.func @make(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 10 : i64, entry_kind = 8 : i32}> attributes {
          dpi.export, dpi.c_identifier = "make", dpi.export_id = 101 : i32,
          dpi.scope_id = 0 : i64, dpi.logical_inputs = 0 : i32,
          dpi.abi_signature = []
        } {
      %node = simulation.class.alloc %ctx :
          !simulation.context -> !simulation.class_handle<@Node>
      simulation.class.virtual_call %node [@Node_touch] slot 0
          signature_id 7 () : (!simulation.class_handle<@Node>) -> ()
      simulation.return
    }
  }
}
