// RUN: talos-opt %s -split-input-file --test-talos-activation-memory='ordering=true elements=true' -o /dev/null 2>&1 | FileCheck %s

// Element-level activation ordering: disjoint queue indices (with lazy-init),
// disjoint int/string assoc keys, disjoint >128-bit 4-state/2-state bit slices,
// and mutually exclusive branches report no repeated writes; overlapping slices
// and dynamic indices report repeated writes.

!c = !simulation.context
!q32 = !simulation.queue<i32, 0>
!rq32 = !simulation.ref<!q32>
!ai = !simulation.assoc_array<i32, i64, true, false>
!as = !simulation.assoc_array<!simulation.string, !simulation.logic<72>, false, false>
!l160 = !simulation.logic<160>
!ql = !simulation.queue<!l160, 0>
!qb = !simulation.queue<i160, 0>
!q8 = !simulation.queue<i8, 0>

simulation.design @element_precision {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !q32 design
  simulation.storage.decl 1 in 0 : i32 design
  simulation.storage.decl 2 in 0 : !ai design
  simulation.storage.decl 3 in 0 : !as design
  simulation.storage.decl 4 in 0 : !ql design
  simulation.storage.decl 5 in 0 : !qb design
  simulation.storage.decl 6 in 0 : !q8 design
  simulation.storage.decl 7 in 0 : i64 design
  simulation.storage.decl 8 in 0 : i1 design
  simulation.code_unit.decl 1 in 0 function hierarchy "dq"
  simulation.code_unit.decl 2 in 0 function hierarchy "da"
  simulation.code_unit.decl 3 in 0 function hierarchy "ds"
  simulation.code_unit.decl 4 in 0 function hierarchy "os"
  simulation.code_unit.decl 5 in 0 function hierarchy "do"
  simulation.code_unit.decl 6 in 0 function hierarchy "eb"

  // Disjoint constant queue indices with lazy-init commits.
  // CHECK-LABEL: activation @disjoint_queue valid=1
  // CHECK: may-write s0[0,64)
  // CHECK-NEXT: repeated{{$}}
  // CHECK-NEXT: element-may s0[0,64):0 s0[0,64):1
  // CHECK-NEXT: element-repeated{{$}}
  simulation.func @disjoint_queue(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %q = simulation.context.storage %c[0] : !rq32
    %in = simulation.context.storage %c[1] : !simulation.ref<i32>
    %c0 = arith.constant 0 : i64
    %c1 = arith.constant 1 : i64
    %v = simulation.ref.load %in : !simulation.ref<i32> -> i32
    %h0 = simulation.ref.load %q : !rq32 -> !q32
    %n0 = simulation.managed.is_null %h0 : (!q32) -> i1
    cf.cond_br %n0, ^a0, ^w0(%h0 : !q32)
  ^a0:
    %new0 = simulation.container.create %c0 <{alignment = 4 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q32
    cf.br ^w0(%new0 : !q32)
  ^w0(%q0: !q32):
    simulation.container.write %q0, %c0, %v : (!q32, i64, i32) -> ()
    cf.cond_br %n0, ^cm0(%q0 : !q32), ^next
  ^cm0(%c0h: !q32):
    simulation.ref.store %c0h to %q : !q32, !rq32
    cf.br ^next
  ^next:
    %h1 = simulation.ref.load %q : !rq32 -> !q32
    %n1 = simulation.managed.is_null %h1 : (!q32) -> i1
    cf.cond_br %n1, ^a1, ^w1(%h1 : !q32)
  ^a1:
    %new1 = simulation.container.create %c0 <{alignment = 4 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q32
    cf.br ^w1(%new1 : !q32)
  ^w1(%q1: !q32):
    simulation.container.write %q1, %c1, %v : (!q32, i64, i32) -> ()
    cf.cond_br %n1, ^cm1(%q1 : !q32), ^done
  ^cm1(%c1h: !q32):
    simulation.ref.store %c1h to %q : !q32, !rq32
    cf.br ^done
  ^done:
    simulation.return
  }

  // Disjoint integer and string associative-array keys.
  // CHECK-LABEL: activation @disjoint_assoc valid=1
  // CHECK: may-write s2[0,64) s3[0,64)
  // CHECK-NEXT: repeated{{$}}
  // CHECK-NEXT: element-may s2[0,64):3 s2[0,64):4 s3[0,64):"a" s3[0,64):"b"
  // CHECK-NEXT: element-repeated{{$}}
  simulation.func @disjoint_assoc(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
    %ai = simulation.context.storage %c[2] : !simulation.ref<!ai>
    %as = simulation.context.storage %c[3] : !simulation.ref<!as>
    %k3 = arith.constant 3 : i32
    %k4 = arith.constant 4 : i32
    %v64 = arith.constant 7 : i64
    %ka = simulation.string.literal "a"
    %kb = simulation.string.literal "b"
    %v72 = simulation.logic.constant 1 : i72, 0 : i72 : !simulation.logic<72>
    %hi = simulation.ref.load %ai : !simulation.ref<!ai> -> !ai
    simulation.assoc.write %hi, %k3, %v64 : (!ai, i32, i64) -> ()
    simulation.assoc.write %hi, %k4, %v64 : (!ai, i32, i64) -> ()
    %hs = simulation.ref.load %as : !simulation.ref<!as> -> !as
    simulation.assoc.write %hs, %ka, %v72 : (!as, !simulation.string, !simulation.logic<72>) -> ()
    simulation.assoc.write %hs, %kb, %v72 : (!as, !simulation.string, !simulation.logic<72>) -> ()
    simulation.return
  }

  // Disjoint vs overlapping >128-bit 4-state and 2-state bit slices.
  // CHECK-LABEL: activation @disjoint_slices valid=1
  // CHECK: may-write s4[0,64) s5[0,64)
  // CHECK-NEXT: repeated{{$}}
  // CHECK-NEXT: element-may s4[0,64):0[0,8) s4[0,64):0[127,131) s5[0,64):0[7,11) s5[0,64):0[127,131)
  // CHECK-NEXT: element-repeated{{$}}
  simulation.func @disjoint_slices(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %ql = simulation.context.storage %c[4] : !simulation.ref<!ql>
    %qb = simulation.context.storage %c[5] : !simulation.ref<!qb>
    %c0 = arith.constant 0 : i64
    %c7 = arith.constant 7 : i64
    %c127 = arith.constant 127 : i64
    %l8 = simulation.logic.constant 5 : i8, 0 : i8 : !simulation.logic<8>
    %l4 = simulation.logic.constant 3 : i4, 0 : i4 : !simulation.logic<4>
    %b4 = arith.constant 2 : i4
    %hl = simulation.ref.load %ql : !simulation.ref<!ql> -> !ql
    %rl0 = simulation.container.read %hl, %c0 : (!ql, i64) -> !l160
    %il0 = simulation.logic.insert %l8 into %rl0 at 0 : (!l160, !simulation.logic<8>) -> !l160
    simulation.container.write %hl, %c0, %il0 : (!ql, i64, !l160) -> ()
    %rl1 = simulation.container.read %hl, %c0 : (!ql, i64) -> !l160
    %il1 = simulation.logic.insert %l4 into %rl1 at 127 : (!l160, !simulation.logic<4>) -> !l160
    simulation.container.write %hl, %c0, %il1 : (!ql, i64, !l160) -> ()
    %hb = simulation.ref.load %qb : !simulation.ref<!qb> -> !qb
    %rb0 = simulation.container.read %hb, %c0 : (!qb, i64) -> i160
    %ib0 = simulation.bits.dyn_insert %b4 into %rb0 at %c7 : (i160, i4, i64) -> i160
    simulation.container.write %hb, %c0, %ib0 : (!qb, i64, i160) -> ()
    %rb1 = simulation.container.read %hb, %c0 : (!qb, i64) -> i160
    %ib1 = simulation.bits.dyn_insert %b4 into %rb1 at %c127 : (i160, i4, i64) -> i160
    simulation.container.write %hb, %c0, %ib1 : (!qb, i64, i160) -> ()
    simulation.return
  }
  // CHECK-LABEL: activation @overlapping_slices valid=1
  // CHECK: may-write s4[0,64)
  // CHECK-NEXT: repeated s4[0,64)
  // CHECK-NEXT: element-may s4[0,64):0[60,72)
  // CHECK-NEXT: element-repeated s4[0,64):0[64,72)
  simulation.func @overlapping_slices(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
    %ql = simulation.context.storage %c[4] : !simulation.ref<!ql>
    %c0 = arith.constant 0 : i64
    %l8 = simulation.logic.constant 5 : i8, 0 : i8 : !simulation.logic<8>
    %hl = simulation.ref.load %ql : !simulation.ref<!ql> -> !ql
    %r0 = simulation.container.read %hl, %c0 : (!ql, i64) -> !l160
    %i0 = simulation.logic.insert %l8 into %r0 at 60 : (!l160, !simulation.logic<8>) -> !l160
    simulation.container.write %hl, %c0, %i0 : (!ql, i64, !l160) -> ()
    %r1 = simulation.container.read %hl, %c0 : (!ql, i64) -> !l160
    %i1 = simulation.logic.insert %l8 into %r1 at 64 : (!l160, !simulation.logic<8>) -> !l160
    simulation.container.write %hl, %c0, %i1 : (!ql, i64, !l160) -> ()
    simulation.return
  }

  // Dynamic index widens and overlaps constant index; exclusive branches do not.
  // CHECK-LABEL: activation @dynamic_overlap valid=1
  // CHECK: may-write s6[0,64)
  // CHECK-NEXT: repeated s6[0,64)
  // CHECK-NEXT: element-may s6[0,64):*
  // CHECK-NEXT: element-repeated s6[0,64):*
  simulation.func @dynamic_overlap(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 8 : i32}> {
    %q = simulation.context.storage %c[6] : !simulation.ref<!q8>
    %ir = simulation.context.storage %c[7] : !simulation.ref<i64>
    %c0 = arith.constant 0 : i64
    %v1 = arith.constant 1 : i8
    %v2 = arith.constant 2 : i8
    %h = simulation.ref.load %q : !simulation.ref<!q8> -> !q8
    simulation.container.write %h, %c0, %v1 : (!q8, i64, i8) -> ()
    %dyn = simulation.ref.load %ir : !simulation.ref<i64> -> i64
    simulation.container.write %h, %dyn, %v2 : (!q8, i64, i8) -> ()
    simulation.return
  }
  // CHECK-LABEL: activation @exclusive_branches valid=1
  // CHECK: may-write s6[0,64)
  // CHECK-NEXT: repeated{{$}}
  // CHECK-NEXT: element-may s6[0,64):0
  // CHECK-NEXT: element-repeated{{$}}
  simulation.func @exclusive_branches(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 6 : i64, entry_kind = 8 : i32}> {
    %q = simulation.context.storage %c[6] : !simulation.ref<!q8>
    %er = simulation.context.storage %c[8] : !simulation.ref<i1>
    %c0 = arith.constant 0 : i64
    %v1 = arith.constant 1 : i8
    %v2 = arith.constant 2 : i8
    %h = simulation.ref.load %q : !simulation.ref<!q8> -> !q8
    %en = simulation.ref.load %er : !simulation.ref<i1> -> i1
    cf.cond_br %en, ^t, ^f
  ^t:
    simulation.container.write %h, %c0, %v1 : (!q8, i64, i8) -> ()
    cf.br ^done
  ^f:
    simulation.container.write %h, %c0, %v2 : (!q8, i64, i8) -> ()
    cf.br ^done
  ^done:
    simulation.return
  }
}
