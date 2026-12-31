// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' \
// RUN:   --test-talos-print-bytecode -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=BYTECODE

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @control {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "control.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "control.child"

    simulation.func @root(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %child = simulation.spawn @child(%ctx) :
          !simulation.context -> !simulation.process
      %activation = simulation.control.enter 7
      simulation.control.boundary %activation resume ^resume body ^body
    ^body:
      simulation.control.leave %activation
      cf.br ^resume
    ^resume:
      simulation.control.disable 7 activation %activation
      simulation.control.disable 9 <{hierarchical = true, outermost_scope}>
      %escape = simulation.control.escape_pending
      %static = simulation.static.once 11
      %deferred = simulation.assert.deferred_once 13
      simulation.assert.deferred_flush
      simulation.monitor.register %child
      simulation.monitor.control true
      %current = simulation.monitor.current
      %enabled = simulation.monitor.enabled
      %descriptor = arith.constant 2 : i32
      %epoch = simulation.file.epoch %ctx : (!simulation.context) -> i64
      %open = simulation.file.bound_channels %ctx, %descriptor, %epoch
          : (!simulation.context, i32, i64) -> i32
      simulation.monitor.register %child file %open epoch %epoch
      simulation.children.disable
      simulation.return
    }

    simulation.func @child(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      simulation.return
    }
  }
}

// NATIVE-DAG: llvm.func @talos_rt_v1_control_enter
// NATIVE-DAG: llvm.func @talos_rt_v1_control_boundary
// NATIVE-DAG: llvm.func @talos_rt_v1_control_leave
// NATIVE-DAG: llvm.func @talos_rt_v1_control_disable
// NATIVE-DAG: llvm.func @talos_rt_v1_control_escape_pending
// NATIVE-DAG: llvm.func @talos_rt_v1_static_once
// NATIVE-DAG: llvm.func @talos_rt_v1_deferred_once
// NATIVE-DAG: llvm.func @talos_rt_v1_monitor_register_logical
// NATIVE-DAG: llvm.func @talos_rt_v1_monitor_control
// NATIVE-DAG: llvm.func @talos_rt_v1_monitor_current
// NATIVE-DAG: llvm.func @talos_rt_v1_monitor_enabled
// NATIVE-DAG: llvm.func @talos_rt_v1_scheduler_disable_children
// NATIVE: llvm.func @root
// NATIVE: llvm.call @talos_rt_v1_control_enter
// NATIVE: llvm.call @talos_rt_v1_control_boundary
// NATIVE: llvm.call @talos_rt_v1_control_leave
// NATIVE: llvm.call @talos_rt_v1_control_disable
// An outermost procedure scope adds its flag to the hierarchical one
// (TALOS_RT_CONTROL_DISABLE_ALL | TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE).
// NATIVE: %[[TARGET:.*]] = llvm.mlir.constant(9 : i64) : i64
// NATIVE-NEXT: %[[FLAGS:.*]] = llvm.mlir.constant(3 : i32) : i32
// NATIVE-NEXT: llvm.call @talos_rt_v1_control_disable(%{{.*}}, %[[TARGET]], %{{.*}}, %[[FLAGS]])
// NATIVE: llvm.call @talos_rt_v1_control_escape_pending
// NATIVE: llvm.call @talos_rt_v1_static_once
// NATIVE: llvm.call @talos_rt_v1_deferred_once
// NATIVE: llvm.call @talos_rt_v1_deferred_flush(%{{.*}}) : (!llvm.ptr) -> ()
// NATIVE: llvm.call @talos_rt_v1_monitor_register_logical
// NATIVE: llvm.call @talos_rt_v1_monitor_control
// NATIVE: llvm.call @talos_rt_v1_monitor_current
// NATIVE: llvm.call @talos_rt_v1_monitor_enabled
// NATIVE: %[[EPOCH:.*]] = llvm.call @talos_rt_v1_file_epoch(%{{.*}}) : (!llvm.ptr) -> i64
// NATIVE: %[[OPEN:.*]] = llvm.call @talos_rt_v1_file_bound_channels(%{{.*}}, %{{.*}}, %[[EPOCH]])
// NATIVE: llvm.call @talos_rt_v1_file_monitor_register_logical(%{{.*}}, %{{.*}}, %[[OPEN]], %[[EPOCH]])
// NATIVE: llvm.call @talos_rt_v1_scheduler_disable_children
// NATIVE-NOT: simulation.control
// NATIVE-NOT: simulation.static.once
// NATIVE-NOT: simulation.assert.deferred_once
// NATIVE-NOT: simulation.monitor
// NATIVE-NOT: simulation.children.disable

// The append-only control-boundary intrinsic stores the nonzero resume
// continuation in flags and takes only the 64-bit dynamic activation token.
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010239 inputs=1 outputs=0 flags={{[1-9][0-9]*}}
// A disable intrinsic keeps the target ID in the low 30 flag bits, an
// outermost procedure scope in bit 30 and every activation in bit 31.
// BYTECODE: intrinsic {{[0-9]+}}: id=0x00010208 inputs=1 outputs=0 flags=7{{$}}
// BYTECODE-NEXT: intrinsic {{[0-9]+}}: id=0x00010208 inputs=0 outputs=0 flags=3221225481{{$}}
// BYTECODE: intrinsic {{[0-9]+}}: id=0x0001023a inputs=0 outputs=1 flags=0
// BYTECODE: site {{[0-9]+}}: signature={{[0-9]+}} id=0x00010239 inputs={{\[[0-9]+\]}} outputs=[]
// BYTECODE: site {{[0-9]+}}: signature={{[0-9]+}} id=0x00010263 inputs=[] outputs=[]
// BYTECODE: site {{[0-9]+}}: signature={{[0-9]+}} id=0x0001026a inputs=[] outputs={{\[[0-9]+\]}}
