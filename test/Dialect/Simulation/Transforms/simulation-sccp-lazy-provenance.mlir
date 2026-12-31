// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-sccp))' > %t.threaded 2> %t.err.threaded
// RUN: talos-opt %s --mlir-disable-threading --pass-pipeline='builtin.module(simulation.design(talos-sim-sccp))' > %t.serial 2> %t.err.serial
// RUN: diff -u %t.serial %t.threaded
// RUN: FileCheck %s < %t.threaded
// RUN: FileCheck %s --check-prefix=DIAG < %t.err.serial

// SCCP derives handle provenance only for functions that read or write nets
// in designs eligible for lifetime net constants, avoiding repeated analyses
// on net-free functions such as indexed storage helpers across solver waves.

// DIAG: talos sim sccp: provenance=0
// DIAG-NEXT: talos sim sccp: provenance=2

module attributes {native.debug_timing} {
  simulation.design @no_nets {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.start"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.check"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.check_copy"
    simulation.storage.decl 0 in 0 : !simulation.packed_array<7 : 0 x i1> design
    simulation.storage.decl 1 in 0 : i1 design
    // CHECK-LABEL: simulation.design @no_nets
    simulation.func @start(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %out = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %a = simulation.call @check(%ctx, %c0) : (!simulation.context, i32) -> i1
      %b = simulation.call @check_copy(%ctx, %c1) : (!simulation.context, i32) -> i1
      %both = arith.andi %a, %b : i1
      simulation.ref.store %both to %out : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func private @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %idx: i32 {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %arr = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
      %wide = arith.extsi %idx : i32 to i65
      %elem = simulation.ref.array_element %arr[%wide] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i65) -> !simulation.ref<i1>
      %val = simulation.ref.load %elem : !simulation.ref<i1> -> i1
      simulation.return %val : i1
    }
    simulation.func private @check_copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %idx: i32 {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %arr = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
      %wide = arith.extsi %idx : i32 to i65
      %elem = simulation.ref.array_element %arr[%wide] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i65) -> !simulation.ref<i1>
      %val = simulation.ref.load %elem : !simulation.ref<i1> -> i1
      simulation.return %val : i1
    }
  }
  simulation.design @with_constant_net {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "reader"
    simulation.code_unit.decl 3 in 0 function hierarchy "helper"
    simulation.net.decl 0 in 0 : !simulation.logic<8> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<8> design
    simulation.storage.decl 0 in 0 : !simulation.logic<8> design
    simulation.storage.decl 1 in 0 : !simulation.packed_array<7 : 0 x i1> design
    // CHECK-LABEL: simulation.design @with_constant_net
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %net = simulation.context.net %ctx[0] : !simulation.net<!simulation.logic<8>>
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<8>>
      %out = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<8>>
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      simulation.driver.drive %driver = %one : !simulation.driver<!simulation.logic<8>>, !simulation.logic<8>
      %reader = simulation.spawn @reader(%ctx, %net, %out) : !simulation.context, !simulation.net<!simulation.logic<8>>, !simulation.ref<!simulation.logic<8>> -> !simulation.process
      simulation.return
    }
    // CHECK-LABEL: simulation.func private @reader
    // CHECK: %[[ONE:.*]] = simulation.logic.constant 1 : i8, 0 : i8
    // CHECK: simulation.ref.store %[[ONE]]
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %net: !simulation.net<!simulation.logic<8>> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %out: !simulation.ref<!simulation.logic<8>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %c0 = arith.constant 0 : i32
      %unused = simulation.call @helper(%ctx, %c0) : (!simulation.context, i32) -> i1
      %value = simulation.net.read %net : !simulation.net<!simulation.logic<8>> -> !simulation.logic<8>
      simulation.ref.store %value to %out : !simulation.logic<8>, !simulation.ref<!simulation.logic<8>>
      simulation.return
    }
    simulation.func private @helper(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %idx: i32 {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %arr = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
      %wide = arith.extsi %idx : i32 to i65
      %elem = simulation.ref.array_element %arr[%wide] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i65) -> !simulation.ref<i1>
      %val = simulation.ref.load %elem : !simulation.ref<i1> -> i1
      simulation.return %val : i1
    }
  }
}
