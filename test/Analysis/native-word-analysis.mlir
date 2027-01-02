// RUN: talos-opt %s --test-talos-native-words -o /dev/null 2>&1 | FileCheck %s

// CHECK: @lane_xor
// CHECK-NEXT: loop 0 init=0 limit=8 stride=1
// CHECK-NEXT: %{{.*}} kind=index
// CHECK: tag=src_ref op=simulation.ref.dyn_extract kind=reference contains_slice=true
// CHECK: tag=src_val op=simulation.ref.load kind=logic
// CHECK: tag=xored op=arith.xori kind=logic
// CHECK: tag=dst_ref op=simulation.ref.dyn_extract kind=reference contains_slice=true

!c = !simulation.context
!r8 = !simulation.ref<i8>
!r1 = !simulation.ref<i1>
module {
  simulation.design @word_lanes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 function hierarchy "lane_xor"

    simulation.func @lane_xor(%ctx: !c {simulation.capture_kind = 0 : i32}, %mask: i1 {simulation.capture_kind = 1 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %src = simulation.context.storage %ctx[0] : !r8
      %dst = simulation.context.storage %ctx[1] : !r8
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c8 = arith.constant 8 : i32
      cf.br ^header(%c0 : i32)
    ^header(%i: i32):
      %cond = arith.cmpi slt, %i, %c8 : i32
      cf.cond_br %cond, ^body, ^exit
    ^body:
      %sr = simulation.ref.dyn_extract %src from %i {test.tag = "src_ref"} : (!r8, i32) -> !r1
      %sv = simulation.ref.load %sr {test.tag = "src_val"} : !r1 -> i1
      %xr = arith.xori %sv, %mask {test.tag = "xored"} : i1
      %dr = simulation.ref.dyn_extract %dst from %i {test.tag = "dst_ref"} : (!r8, i32) -> !r1
      simulation.ref.store %xr to %dr : i1, !r1
      %next = arith.addi %i, %c1 : i32
      cf.br ^header(%next : i32)
    ^exit:
      simulation.return
    }
  }
}
