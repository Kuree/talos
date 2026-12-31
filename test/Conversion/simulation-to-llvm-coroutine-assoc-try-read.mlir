// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s --check-prefix=BYTECODE

// IEEE 1800-2023 7.8.6, 7.9.11: try_read returns the entry and its presence in
// one runtime call. It passes the source location and the number of the read,
// so that the warning is printed once. A quiet one passes neither. A 4-state
// key inside a map member's declared default does not make the enclosing struct
// 4-state.

!map = !simulation.assoc_array<!simulation.logic<3>, i32, false, false>
!row = !simulation.unpacked_struct<[
  #simulation.field<name = "m", type = !map, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = [#simulation.frozen_constant<value = [-3 : i3, 0 : i3], isSigned = false> : !simulation.logic<3>, #simulation.frozen_constant<value = [8 : i32, 0 : i32], isSigned = true> : i32, #simulation.frozen_constant<value = [7 : i32, 0 : i32], isSigned = true> : i32], isSigned = false> : !map>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @assoc_try_read {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.probe"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %process = simulation.spawn @probe(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @probe(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %aa = simulation.assoc.create <{
        alignment = 1 : i64,
        bit_width = 64 : i64,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<aggregate>,
        key_kind = #simulation.assoc_key_kind<unsigned>,
        key_width = 3 : i64,
        trace_kinds = array<i32: 3>,
        trace_offsets = array<i64: 0>,
        type_id = 11 : i64,
        value_size = 8 : i64
      }> : () -> !simulation.assoc_array<!simulation.logic<3>, !row, false, false>
      %key = simulation.logic.constant 0 : i3, 2 : i3 : !simulation.logic<3>
      %entry, %a_present = simulation.assoc.try_read %aa, %key {simulation.assoc_read_site = 5 : i32} :
        (!simulation.assoc_array<!simulation.logic<3>, !row, false, false>, !simulation.logic<3>) -> (!row, i1)
      %qentry, %qa_present = simulation.assoc.try_read %aa, %key <{quiet}> :
        (!simulation.assoc_array<!simulation.logic<3>, !row, false, false>, !simulation.logic<3>) -> (!row, i1)
      %eentry, %ea_present = simulation.assoc.try_read %aa, %key <{entry_only, quiet}> :
        (!simulation.assoc_array<!simulation.logic<3>, !row, false, false>, !simulation.logic<3>) -> (!row, i1)
      simulation.return
    }
  }
}

// Both reads pass a null unknown plane and its size of 0 because !row is 2-state
// despite its map initializer's 4-state key constant.
// CHECK-LABEL: llvm.func @probe(
// CHECK: %[[UNKNOWN:[0-9]+]] = llvm.mlir.zero : !llvm.ptr{{[[:space:]]+}}%[[SITE:[0-9]+]] = llvm.mlir.addressof @__talos_assoc_read.0 : !llvm.ptr
// CHECK: %[[ZERO:.*]] = llvm.mlir.constant(0 : i64) : i64
// CHECK: %[[NUMBER:.*]] = llvm.mlir.constant(5 : i32) : i32
// CHECK: llvm.call @talos_rt_v1_assoc_try_read(%{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %[[UNKNOWN]], %[[ZERO]], %[[PRESENT:.*]], %[[SITE]], %[[NUMBER]])
// CHECK: llvm.load %[[PRESENT]] {{.*}} : !llvm.ptr -> i32
// CHECK: llvm.mlir.zero : !llvm.ptr{{[[:space:]]+}}%[[QUIET:[0-9]+]] = llvm.mlir.zero : !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_assoc_try_read({{.*}}, %[[QUIET]], %{{.*}})
// CHECK: llvm.call @talos_rt_v1_assoc_read_quiet({{.*}})
//
// BYTECODE: id=0x00010439 inputs=2 outputs=2 flags={{[2-9]|[1-9][0-9]+}}
// BYTECODE: id=0x00010439 inputs=2 outputs=2 flags=1
// BYTECODE: id=0x00010439 inputs=2 outputs=2 flags=0
