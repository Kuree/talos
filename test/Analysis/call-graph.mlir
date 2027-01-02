// RUN: talos-opt %s --test-talos-call-graph -o /dev/null 2>&1 | FileCheck %s

// CHECK: @entry recursive=false callers=0 calls=[simulation.call->{@ping}, simulation.class.virtual_call->{@impl_derived}, simulation.dpi.call->{@exported}]
// CHECK: @ping recursive=true callers=2 calls=[simulation.call->{@pong}]
// CHECK: @pong recursive=true callers=1 calls=[simulation.call->{@ping}]
// CHECK: @impl_derived recursive=false callers=1 calls=[]
// CHECK: @exported recursive=false callers=1 calls=[]

!c = !simulation.context
!h = !simulation.class_handle<@Base>
module {
  simulation.design @cg {
    simulation.scope.decl 0
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @Base_f of @Base slot 0 signature_id 11 implemented_by @impl_derived : (!c, !h) -> () <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
    simulation.code_unit.decl 1 in 0 function hierarchy "entry"
    simulation.code_unit.decl 2 in 0 function hierarchy "ping"
    simulation.code_unit.decl 3 in 0 function hierarchy "pong"
    simulation.code_unit.decl 4 in 0 function hierarchy "impl_derived"
    simulation.code_unit.decl 5 in 0 function hierarchy "exported"

    simulation.func @entry(%ctx: !c {simulation.capture_kind = 0 : i32}, %obj: !h {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      simulation.call @ping(%ctx) : (!c) -> ()
      simulation.class.virtual_call %obj[@Base_f] slot 0 signature_id 11() : (!h) -> ()
      %s = simulation.dpi.call "c_ctx" id 1 scope 0 context %ctx : !c() <{abi_signature = [], is_context = true, is_pure = false, is_task = false, source_column = 1 : i32, source_file = "cg.sv", source_line = 1 : i32}> : () -> !runtime.status
      simulation.return
    }

    simulation.func @ping(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      simulation.call @pong(%ctx) : (!c) -> ()
      simulation.return
    }

    simulation.func @pong(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      simulation.call @ping(%ctx) : (!c) -> ()
      simulation.return
    }

    simulation.func @impl_derived(%ctx: !c {simulation.capture_kind = 0 : i32}, %self: !h {simulation.capture_kind = 2 : i32}) <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      simulation.return
    }

    simulation.func @exported(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> attributes {dpi.export} {
      simulation.return
    }
  }
}
