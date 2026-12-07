// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s --check-prefix=NATIVE
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' | FileCheck %s --check-prefix=BYTECODE

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @event_create {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.process"

    simulation.class.decl @Holder id 1 <{
      is_abstract = false, is_final = false, is_interface = false
    }>
    simulation.class.field @Holder_event of @Holder at 0 : !simulation.event <{
      is_static = false, is_weak = false
    }>

    simulation.func @process(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %object = simulation.class.alloc %ctx :
          !simulation.context -> !simulation.class_handle<@Holder>
      %event = simulation.event.create
      %field = simulation.class.field_ref %object[@Holder_event] :
          !simulation.class_handle<@Holder> ->
          !simulation.managed_ref<!simulation.event, @Holder>
      simulation.managed.store %event to %field :
          !simulation.event,
          !simulation.managed_ref<!simulation.event, @Holder>
      %loaded = simulation.managed.load %field :
          !simulation.managed_ref<!simulation.event, @Holder> ->
          !simulation.event
      %same = simulation.event.equal %event, %loaded
      simulation.return
    }
  }
}

// NATIVE-DAG: llvm.func @talos_rt_v1_scheduler_event_create
// NATIVE-LABEL: llvm.func @process
// NATIVE: llvm.call @talos_rt_v1_scheduler_event_create
// NATIVE: %[[EVENT:.*]] = llvm.load %{{.*}} {alignment = 8 : i64} : !llvm.ptr -> i64
// An event holds no managed word: the store goes in place until a watch or
// an override sets the object's write-hooks word.
// NATIVE: %[[HOOKS:.*]] = llvm.load %{{.*}} {alignment = 4 : i64} : !llvm.ptr -> i32
// NATIVE-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32) : i32
// NATIVE-NEXT: %[[HOOKED:.*]] = llvm.icmp "ne" %[[HOOKS]], %[[ZERO]] : i32
// NATIVE-NEXT: llvm.cond_br %[[HOOKED]], ^[[WRITE:bb[0-9]+]], ^[[DIRECT:bb[0-9]+]]
// NATIVE-NEXT: ^[[DIRECT]]:
// NATIVE-NEXT: llvm.store %[[EVENT]], %{{.*}} {alignment = 8 : i64} : i64, !llvm.ptr
// NATIVE-NEXT: llvm.br ^[[RESUME:bb[0-9]+]]
// NATIVE-NEXT: ^[[WRITE]]:
// NATIVE: llvm.call @talos_rt_v1_object_write
// NATIVE: ^[[RESUME]]:
// The load reads the field in place.
// NATIVE-NOT: llvm.call @talos_rt_v1_object_read
// NATIVE: %[[LOADED:.*]] = llvm.load %{{.*}} {alignment = 8 : i64} : !llvm.ptr -> i64
// NATIVE-NEXT: llvm.icmp "eq" %[[EVENT]], %[[LOADED]] : i64

// BYTECODE: runtime.bytecode_image = array<i8: 79, 66, 66, 67, 68, 83, 49, 0
// BYTECODE: simulation.class.field @Holder_event of @Holder at 0 offset 8 : !simulation.event
// BYTECODE: runtime.bytecode_function = 0 : i32
