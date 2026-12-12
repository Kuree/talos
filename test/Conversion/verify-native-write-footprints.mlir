// RUN: talos-opt %s --verify-native-write-footprints -split-input-file -verify-diagnostics

// Each owner's closure (its descriptor's entries and the functions they call
// or take the address of) stores only into the containers of the roots its
// actor-root rows declare. Root 1 is byte 0, root 2 byte 1 and root 3 the
// 128-bit root at bytes [8, 24). Actor slot 0 declares root 1 and stores
// into root 2 through a callee; slot 1 declares roots 2 and 3, and its dynamic
// store's written bits stay in root 3. Slot 2 is unscoped: its footprint is
// open, so its stores are not checked. Slot 3 is unscoped for its reads but
// its writes are complete (flags 20): it declares root 1 and stores root 3.

llvm.func @talos_rt_v1_native_state_register_static(!llvm.ptr, i32, i64, i64) -> i32 attributes {native.runtime_entry = #native.runtime_entry<native_state_register_static>}
llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<24xi8>) : !llvm.array<24 x i8>
llvm.mlir.global internal @__talos_state_unknown(dense<0> : tensor<24xi8>) : !llvm.array<24 x i8>

llvm.func @register(%context: !llvm.ptr) {
  %one = llvm.mlir.constant(1 : i32) : i32
  %two = llvm.mlir.constant(2 : i32) : i32
  %three = llvm.mlir.constant(3 : i32) : i32
  %zero = llvm.mlir.constant(0 : i64) : i64
  %eight = llvm.mlir.constant(8 : i64) : i64
  %sixtyFour = llvm.mlir.constant(64 : i64) : i64
  %wide = llvm.mlir.constant(128 : i64) : i64
  %a = llvm.call @talos_rt_v1_native_state_register_static(%context, %one, %zero, %eight) : (!llvm.ptr, i32, i64, i64) -> i32
  %b = llvm.call @talos_rt_v1_native_state_register_static(%context, %two, %eight, %eight) : (!llvm.ptr, i32, i64, i64) -> i32
  %c = llvm.call @talos_rt_v1_native_state_register_static(%context, %three, %sixtyFour, %wide) : (!llvm.ptr, i32, i64, i64) -> i32
  llvm.return
}

llvm.mlir.global internal constant @__talos_aot_static_actor_roots_v1([[0 : i32, 0 : i32, 8 : i32, 0 : i32, 0 : i64, 0 : i64], [0 : i32, 1 : i32, 2 : i32, 0 : i32, 0 : i64, 8 : i64], [0 : i32, 2 : i32, 1 : i32, 0 : i32, 0 : i64, 0 : i64], [1 : i32, 0 : i32, 8 : i32, 0 : i32, 0 : i64, 0 : i64], [1 : i32, 2 : i32, 2 : i32, 0 : i32, 0 : i64, 8 : i64], [1 : i32, 3 : i32, 3 : i32, 0 : i32, 0 : i64, 128 : i64], [2 : i32, 0 : i32, 4 : i32, 0 : i32, 0 : i64, 0 : i64], [3 : i32, 0 : i32, 20 : i32, 0 : i32, 0 : i64, 0 : i64], [3 : i32, 1 : i32, 2 : i32, 0 : i32, 0 : i64, 8 : i64]]) : !llvm.array<9 x struct<(i32, i32, i32, i32, i64, i64)>>

// The spawn plan's field 7 is the actor slot; its descriptor's fields 6-8
// are the native requirements, execute and destroy entries.
llvm.mlir.global internal constant @slot0.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot0.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(0 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot0.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot0.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %2 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot0.execute(%value: i8) {
  schedule.state.store %value, @__talos_state_value[0] <{alignment = 1 : i64}> : i8
  llvm.call @slot0.helper(%value) : (i8) -> ()
  llvm.return
}
llvm.func @slot0.helper(%value: i8) {
  // The unknown plane is checked as the value plane is.
  // expected-error @+2 {{stores state plane bytes [1, 2) of static root 2 outside the write footprint of actor slot 0, in slot0.helper}}
  // expected-note @+1 {{actor slot 1 declares writing the root}}
  schedule.state.store %value, @__talos_state_unknown[1] <{alignment = 1 : i64}> : i8
  llvm.return
}

llvm.mlir.global internal constant @slot1.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot1.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(1 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot1.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot1.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %2 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot1.execute(%value: i8, %word: i64, %offset: i64) {
  schedule.state.store %value, @__talos_state_value[1] <{alignment = 1 : i64}> : i8
  // A dynamic store's window spans root 3 and the padding after root 2;
  // its written bits are in root 3.
  schedule.state.store %word, @__talos_state_value[%offset] <{alignment = 1 : i64, window = array<i64: 2, 24>, written_bits = array<i64: 72, 64>}> : i64
  llvm.return
}

llvm.mlir.global internal constant @slot2.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot2.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(2 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot2.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot2.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %2 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot2.execute(%value: i8) {
  schedule.state.store %value, @__talos_state_value[0] <{alignment = 1 : i64}> : i8
  llvm.return
}

llvm.mlir.global internal constant @slot3.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot3.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(3 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot3.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot3.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %2 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot3.execute(%value: i8) {
  schedule.state.store %value, @__talos_state_value[0] <{alignment = 1 : i64}> : i8
  // expected-error @+2 {{stores state plane bytes [16, 17) of static root 3 outside the write footprint of actor slot 3, in slot3.execute}}
  // expected-note @+1 {{actor slot 1 declares writing the root}}
  schedule.state.store %value, @__talos_state_value[16] <{alignment = 1 : i64}> : i8
  llvm.return
}

// -----

// An owner whose code hands a plane's address to generated code, or stores
// at bytes the IR does not bound, has no checkable footprint.

llvm.func @talos_rt_v1_native_state_register_static(!llvm.ptr, i32, i64, i64) -> i32 attributes {native.runtime_entry = #native.runtime_entry<native_state_register_static>}
llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<8xi8>) : !llvm.array<8 x i8>

llvm.func @register(%context: !llvm.ptr) {
  %one = llvm.mlir.constant(1 : i32) : i32
  %zero = llvm.mlir.constant(0 : i64) : i64
  %sixtyFour = llvm.mlir.constant(64 : i64) : i64
  %a = llvm.call @talos_rt_v1_native_state_register_static(%context, %one, %zero, %sixtyFour) : (!llvm.ptr, i32, i64, i64) -> i32
  llvm.return
}

llvm.mlir.global internal constant @__talos_aot_static_actor_roots_v1([[0 : i32, 0 : i32, 8 : i32, 0 : i32, 0 : i64, 0 : i64], [0 : i32, 1 : i32, 2 : i32, 0 : i32, 0 : i64, 64 : i64]]) : !llvm.array<2 x struct<(i32, i32, i32, i32, i64, i64)>>

llvm.mlir.global internal constant @slot0.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot0.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(0 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot0.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot0.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %3 = llvm.mlir.addressof @slot0.destroy : !llvm.ptr
  %4 = llvm.insertvalue %3, %2[8] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %4 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @consume(!llvm.ptr)
llvm.func @slot0.execute() {
  %plane = schedule.state.address @__talos_state_value : !llvm.ptr
  // expected-error @+1 {{hands a state plane's address to generated code, in slot0.execute, run by actor slot 0}}
  llvm.call @consume(%plane) : (!llvm.ptr) -> ()
  llvm.return
}
llvm.func @slot0.destroy(%value: i8, %offset: i64) {
  // expected-error @+1 {{stores to a state plane at bytes the IR does not bound, in slot0.destroy, run by the process destroy callbacks}}
  schedule.state.store %value, @__talos_state_value[%offset] <{alignment = 1 : i64}> : i8
  llvm.return
}

// -----

// An address derived from a plane's address is written through too. Root 1
// is bytes [0, 1) and root 2 bytes [8, 9), in the plane's next word; actor
// slot 0 declares root 1 only. The runtime calls a destroy callback outside
// the actor's writer bracket: it stores no root, not even a declared one.

llvm.func @talos_rt_v1_native_state_register_static(!llvm.ptr, i32, i64, i64) -> i32 attributes {native.runtime_entry = #native.runtime_entry<native_state_register_static>}
llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<16xi8>) : !llvm.array<16 x i8>

llvm.func @register(%context: !llvm.ptr) {
  %one = llvm.mlir.constant(1 : i32) : i32
  %two = llvm.mlir.constant(2 : i32) : i32
  %zero = llvm.mlir.constant(0 : i64) : i64
  %eight = llvm.mlir.constant(8 : i64) : i64
  %sixtyFour = llvm.mlir.constant(64 : i64) : i64
  %a = llvm.call @talos_rt_v1_native_state_register_static(%context, %one, %zero, %eight) : (!llvm.ptr, i32, i64, i64) -> i32
  %b = llvm.call @talos_rt_v1_native_state_register_static(%context, %two, %sixtyFour, %eight) : (!llvm.ptr, i32, i64, i64) -> i32
  llvm.return
}

llvm.mlir.global internal constant @__talos_aot_static_actor_roots_v1([[0 : i32, 0 : i32, 8 : i32, 0 : i32, 0 : i64, 0 : i64], [0 : i32, 1 : i32, 2 : i32, 0 : i32, 0 : i64, 64 : i64]]) : !llvm.array<2 x struct<(i32, i32, i32, i32, i64, i64)>>

llvm.mlir.global internal constant @slot0.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot0.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(0 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot0.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot0.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %3 = llvm.mlir.addressof @slot0.destroy : !llvm.ptr
  %4 = llvm.insertvalue %3, %2[8] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %4 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot0.execute(%value: i8, %choose: i1, %other: !llvm.ptr) {
  %plane = schedule.state.address @__talos_state_value : !llvm.ptr
  %own = llvm.load %plane : !llvm.ptr -> i8
  llvm.store %own, %plane : i8, !llvm.ptr
  %next = llvm.getelementptr %plane[8] : (!llvm.ptr) -> !llvm.ptr, i8
  // expected-error @+1 {{stores state plane bytes [8, 9) of static root 2 outside the write footprint of actor slot 0, in slot0.execute}}
  llvm.store %value, %next : i8, !llvm.ptr
  llvm.call @slot0.helper(%value, %choose, %other) : (i8, i1, !llvm.ptr) -> ()
  llvm.return
}
llvm.func @slot0.helper(%value: i8, %choose: i1, %other: !llvm.ptr) {
  %plane = schedule.state.address @__talos_state_value : !llvm.ptr
  // expected-error @+1 {{uses a state plane's address in a way the write footprint check does not follow, in slot0.helper, run by actor slot 0}}
  %either = llvm.select %choose, %plane, %other : i1, !llvm.ptr
  llvm.store %value, %either : i8, !llvm.ptr
  llvm.return
}
llvm.func @slot0.destroy(%value: i8) {
  %plane = schedule.state.address @__talos_state_value : !llvm.ptr
  // expected-error @+2 {{stores state plane bytes [0, 1) of static root 1 outside the write footprint of the process destroy callbacks, in slot0.destroy}}
  // expected-note @+1 {{actor slot 0 declares writing the root}}
  llvm.store %value, %plane : i8, !llvm.ptr
  llvm.return
}

// -----

// A raw reference to a plane's global is the plane's address, and an actor
// with an open footprint still has its destroy callback checked. Root 1 is
// bytes [0, 1) and root 2 bytes [8, 9); actor slot 0 declares root 1 only,
// and slot 1 is unscoped (open).

llvm.func @talos_rt_v1_native_state_register_static(!llvm.ptr, i32, i64, i64) -> i32 attributes {native.runtime_entry = #native.runtime_entry<native_state_register_static>}
llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<16xi8>) : !llvm.array<16 x i8>

llvm.func @register(%context: !llvm.ptr) {
  %one = llvm.mlir.constant(1 : i32) : i32
  %two = llvm.mlir.constant(2 : i32) : i32
  %zero = llvm.mlir.constant(0 : i64) : i64
  %eight = llvm.mlir.constant(8 : i64) : i64
  %sixtyFour = llvm.mlir.constant(64 : i64) : i64
  %a = llvm.call @talos_rt_v1_native_state_register_static(%context, %one, %zero, %eight) : (!llvm.ptr, i32, i64, i64) -> i32
  %b = llvm.call @talos_rt_v1_native_state_register_static(%context, %two, %sixtyFour, %eight) : (!llvm.ptr, i32, i64, i64) -> i32
  llvm.return
}

llvm.mlir.global internal constant @__talos_aot_static_actor_roots_v1([[0 : i32, 0 : i32, 8 : i32, 0 : i32, 0 : i64, 0 : i64], [0 : i32, 1 : i32, 2 : i32, 0 : i32, 0 : i64, 64 : i64], [1 : i32, 0 : i32, 4 : i32, 0 : i32, 0 : i64, 0 : i64]]) : !llvm.array<3 x struct<(i32, i32, i32, i32, i64, i64)>>

llvm.mlir.global internal constant @slot0.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot0.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(0 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot0.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot0.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %2 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot0.execute(%value: i8) {
  %plane = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
  llvm.store %value, %plane : i8, !llvm.ptr
  %next = llvm.getelementptr %plane[8] : (!llvm.ptr) -> !llvm.ptr, i8
  // expected-error @+1 {{stores state plane bytes [8, 9) of static root 2 outside the write footprint of actor slot 0, in slot0.execute}}
  llvm.store %value, %next : i8, !llvm.ptr
  llvm.return
}

llvm.mlir.global internal constant @slot1.__talos_spawn_plan() : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)> {
  %0 = llvm.mlir.zero : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %1 = llvm.mlir.addressof @slot1.__talos_process_descriptor : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[0] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  %3 = llvm.mlir.constant(1 : i32) : i32
  %4 = llvm.insertvalue %3, %2[7] : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
  llvm.return %4 : !llvm.struct<(ptr, i64, ptr, ptr, ptr, i64, i32, i32)>
}
llvm.mlir.global internal constant @slot1.__talos_process_descriptor() : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)> {
  %0 = llvm.mlir.zero : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %1 = llvm.mlir.addressof @slot1.execute : !llvm.ptr
  %2 = llvm.insertvalue %1, %0[7] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  %3 = llvm.mlir.addressof @slot1.destroy : !llvm.ptr
  %4 = llvm.insertvalue %3, %2[8] : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
  llvm.return %4 : !llvm.struct<(i32, i32, i32, i32, i32, i32, ptr, ptr, ptr)>
}
llvm.func @slot1.execute(%value: i8) {
  schedule.state.store %value, @__talos_state_value[8] <{alignment = 1 : i64}> : i8
  llvm.return
}
llvm.func @slot1.destroy(%value: i8) {
  // expected-error @+2 {{stores state plane bytes [0, 1) of static root 1 outside the write footprint of the process destroy callbacks, in slot1.destroy}}
  // expected-note @+1 {{actor slot 0 declares writing the root}}
  schedule.state.store %value, @__talos_state_value[0] <{alignment = 1 : i64}> : i8
  llvm.return
}
