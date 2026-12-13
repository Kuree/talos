// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

module attributes {simulation.gc_polled, llvm.data_layout = "e-p:64:64-i64:64", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @endless {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.class_handle<@Base> design
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.loop"
    simulation.code_unit.decl 2 in 0 task hierarchy "Base.work"
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.method @method of @Base slot 0 signature_id 1 implemented_by @work :
      (!simulation.context, !simulation.class_handle<@Base>) -> ()
      <{is_final = false, is_pure = false, is_static = false, is_task = true, is_virtual = true}>
    simulation.func @work(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
                          %obj: !simulation.class_handle<@Base> {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 12 : i32}> {
      simulation.return
    }
    simulation.func @loop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      cf.br ^again
    ^again:
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.class_handle<@Base>>
      %obj = simulation.ref.load %ref : !simulation.ref<!simulation.class_handle<@Base>> -> !simulation.class_handle<@Base>
      simulation.class.virtual_task_call %obj[@method] slot 0 signature_id 1 () arguments 0 to ^again :
        (!simulation.class_handle<@Base>) -> ()
    }
  }
}
// CHECK-LABEL: llvm.func @loop.__talos_coro_ramp(
// CHECK: llvm.call @talos_rt_v1_method_task_activate
// CHECK: llvm.call @talos_rt_v1_scheduler_fail
// CHECK-NEXT: llvm.br
