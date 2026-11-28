// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 9.7, 8.20: a method that kills the process that called it
// returns TALOS_RT_PROCESS_KILLED_CURRENT (23) whether it runs through dynamic
// dispatch or through a function that dispatches. Either way the calling
// process then terminates without a failure, as for a kill in its own body.
// The other statuses of a dispatch keep failing.

// CHECK-LABEL: llvm.func @caller(
// CHECK: %[[DISPATCHED:.*]] = llvm.call %{{.*}}(%{{.*}}) : !llvm.ptr, (!llvm.ptr, i64, i64) -> i32
// CHECK: llvm.cond_br %{{.*}}, ^{{.*}}, ^[[FAILED:bb[0-9]+]]
// CHECK-NOT: llvm.mlir.constant(23 : i32)
// CHECK: ^[[FAILED]]:
// CHECK-NEXT: %[[KILLED:.*]] = llvm.mlir.constant(23 : i32)
// CHECK-NEXT: %[[IS_KILLED:.*]] = llvm.icmp "eq" %[[DISPATCHED]], %[[KILLED]]
// CHECK-NEXT: %[[OK:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: llvm.select %[[IS_KILLED]], %[[OK]], %[[DISPATCHED]]

// CHECK-LABEL: llvm.func @wrapped(
// CHECK: %[[WRAPPED:.*]] = llvm.call @use(
// CHECK: llvm.cond_br %{{.*}}, ^{{.*}}, ^[[WRAPPED_FAILED:bb[0-9]+]]
// CHECK: ^[[WRAPPED_FAILED]]:
// CHECK-NEXT: %[[WRAPPED_KILLED:.*]] = llvm.mlir.constant(23 : i32)
// CHECK-NEXT: %[[WRAPPED_IS_KILLED:.*]] = llvm.icmp "eq" %[[WRAPPED]], %[[WRAPPED_KILLED]]
// CHECK-NEXT: %[[WRAPPED_OK:.*]] = llvm.mlir.constant(0 : i32)
// CHECK-NEXT: llvm.select %[[WRAPPED_IS_KILLED]], %[[WRAPPED_OK]], %[[WRAPPED]]

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @dispatch_kill {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.caller"
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.wrapped"
    simulation.code_unit.decl 4 in 0 function hierarchy "C.die"
    simulation.code_unit.decl 5 in 0 function hierarchy "top.use"
    simulation.class.decl @C id 1 {is_abstract = false, is_final = false, is_interface = false}
    simulation.class.method @C_die of @C slot 0 signature_id 1 implemented_by @c_die : (!simulation.context, !simulation.class_handle<@C>, !simulation.process) -> () {is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %a = simulation.spawn @caller(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @wrapped(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func @caller(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 2 : i64} {
      %object = simulation.class.null : !simulation.class_handle<@C>
      %current = simulation.process.current
      simulation.class.virtual_call %object[@C_die] slot 0 signature_id 1 (%current) : (!simulation.class_handle<@C>, !simulation.process) -> ()
      simulation.return
    }

    simulation.func @wrapped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        attributes {entry_kind = 1 : i32, code_unit_id = 3 : i64} {
      %object = simulation.class.null : !simulation.class_handle<@C>
      %current = simulation.process.current
      simulation.call @use(%ctx, %object, %current) : (!simulation.context, !simulation.class_handle<@C>, !simulation.process) -> ()
      simulation.return
    }

    simulation.func private @c_die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 4 : i64} {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }

    simulation.func private @use(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %this: !simulation.class_handle<@C> {simulation.capture_kind = 1 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        attributes {entry_kind = 8 : i32, code_unit_id = 5 : i64} {
      simulation.class.virtual_call %this[@C_die] slot 0 signature_id 1 (%target) : (!simulation.class_handle<@C>, !simulation.process) -> ()
      simulation.return
    }
  }
}
