// RUN: talos-opt %s -split-input-file --test-talos-activation-memory='ordering=true elements=true' -o /dev/null 2>&1 | FileCheck %s

// Disjoint constant queue indices with lazy-init commits: conservative
// may-write keeps the container root, while repeated writes stay empty.
// CHECK-LABEL: activation @disjoint_queue valid=1
// CHECK: may-write s0[0,64)
// CHECK-NEXT: repeated{{$}}
// CHECK-NEXT: element-may s0[0,64):0 s0[0,64):1
// CHECK-NEXT: element-repeated{{$}}
!q = !simulation.queue<i32, 0>
!qref = !simulation.ref<!q>
module {
  simulation.design @disjoint_queue_indices {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 function hierarchy "disjoint_queue"
    simulation.func @disjoint_queue(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %in = simulation.context.storage %ctx[1] : !simulation.ref<i32>
      %c0 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i64
      %v = simulation.ref.load %in : !simulation.ref<i32> -> i32
      %h0 = simulation.ref.load %q : !qref -> !q
      %n0 = simulation.managed.is_null %h0 : (!q) -> i1
      cf.cond_br %n0, ^alloc0, ^w0(%h0 : !q)
    ^alloc0:
      %new0 = simulation.container.create %c0 <{alignment = 4 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
      cf.br ^w0(%new0 : !q)
    ^w0(%q0: !q):
      simulation.container.write %q0, %c0, %v : (!q, i64, i32) -> ()
      cf.cond_br %n0, ^commit0(%q0 : !q), ^next
    ^commit0(%c0h: !q):
      simulation.ref.store %c0h to %q : !q, !qref
      cf.br ^next
    ^next:
      %h1 = simulation.ref.load %q : !qref -> !q
      %n1 = simulation.managed.is_null %h1 : (!q) -> i1
      cf.cond_br %n1, ^alloc1, ^w1(%h1 : !q)
    ^alloc1:
      %new1 = simulation.container.create %c0 <{alignment = 4 : i64, bit_width = 32 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 4 : i64}> : (i64) -> !q
      cf.br ^w1(%new1 : !q)
    ^w1(%q1: !q):
      simulation.container.write %q1, %c1, %v : (!q, i64, i32) -> ()
      cf.cond_br %n1, ^commit1(%q1 : !q), ^done
    ^commit1(%c1h: !q):
      simulation.ref.store %c1h to %q : !q, !qref
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}

// -----

// Disjoint constant integer and string associative-array keys produce no
// repeated writes.
// CHECK-LABEL: activation @disjoint_assoc valid=1
// CHECK: may-write s0[0,64) s1[0,64)
// CHECK-NEXT: repeated{{$}}
// CHECK-NEXT: element-may s0[0,64):3 s0[0,64):4 s1[0,64):"a" s1[0,64):"b"
// CHECK-NEXT: element-repeated{{$}}
!ai = !simulation.assoc_array<i32, i64, true, false>
!as = !simulation.assoc_array<!simulation.string, !simulation.logic<72>, false, false>
module {
  simulation.design @disjoint_assoc_keys {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !ai design
    simulation.storage.decl 1 in 0 : !as design
    simulation.code_unit.decl 1 in 0 function hierarchy "disjoint_assoc"
    simulation.func @disjoint_assoc(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %ai = simulation.context.storage %ctx[0] : !simulation.ref<!ai>
      %as = simulation.context.storage %ctx[1] : !simulation.ref<!as>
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
  }
}

// -----

// Disjoint constant bit ranges in 4-state (>128 bit) and 2-state (>128 bit)
// container elements via read-modify-write produce no repeated writes, while
// overlapping slices do.
// CHECK-LABEL: activation @disjoint_slices valid=1
// CHECK: may-write s0[0,64) s1[0,64)
// CHECK-NEXT: repeated{{$}}
// CHECK-NEXT: element-may s0[0,64):0[0,8) s0[0,64):0[127,131) s1[0,64):0[7,11) s1[0,64):0[127,131)
// CHECK-NEXT: element-repeated{{$}}
// CHECK-LABEL: activation @overlapping_slices valid=1
// CHECK: may-write s0[0,64)
// CHECK-NEXT: repeated s0[0,64)
// CHECK-NEXT: element-may s0[0,64):0[60,72)
// CHECK-NEXT: element-repeated s0[0,64):0[64,72)
!ql = !simulation.queue<!simulation.logic<160>, 0>
!qb = !simulation.queue<i160, 0>
module {
  simulation.design @bit_range_precision {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !ql design
    simulation.storage.decl 1 in 0 : !qb design
    simulation.code_unit.decl 1 in 0 function hierarchy "disjoint_slices"
    simulation.code_unit.decl 2 in 0 function hierarchy "overlapping_slices"
    simulation.func @disjoint_slices(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %ql = simulation.context.storage %ctx[0] : !simulation.ref<!ql>
      %qb = simulation.context.storage %ctx[1] : !simulation.ref<!qb>
      %c0 = arith.constant 0 : i64
      %c7 = arith.constant 7 : i64
      %c127 = arith.constant 127 : i64
      %l8 = simulation.logic.constant 5 : i8, 0 : i8 : !simulation.logic<8>
      %l4 = simulation.logic.constant 3 : i4, 0 : i4 : !simulation.logic<4>
      %b4 = arith.constant 2 : i4
      %hl = simulation.ref.load %ql : !simulation.ref<!ql> -> !ql
      %rl0 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %il0 = simulation.logic.insert %l8 into %rl0 at 0 : (!simulation.logic<160>, !simulation.logic<8>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %il0 : (!ql, i64, !simulation.logic<160>) -> ()
      %rl1 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %il1 = simulation.logic.insert %l4 into %rl1 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %il1 : (!ql, i64, !simulation.logic<160>) -> ()
      %hb = simulation.ref.load %qb : !simulation.ref<!qb> -> !qb
      %rb0 = simulation.container.read %hb, %c0 : (!qb, i64) -> i160
      %ib0 = simulation.bits.dyn_insert %b4 into %rb0 at %c7 : (i160, i4, i64) -> i160
      simulation.container.write %hb, %c0, %ib0 : (!qb, i64, i160) -> ()
      %rb1 = simulation.container.read %hb, %c0 : (!qb, i64) -> i160
      %ib1 = simulation.bits.dyn_insert %b4 into %rb1 at %c127 : (i160, i4, i64) -> i160
      simulation.container.write %hb, %c0, %ib1 : (!qb, i64, i160) -> ()
      simulation.return
    }
    simulation.func @overlapping_slices(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %ql = simulation.context.storage %ctx[0] : !simulation.ref<!ql>
      %c0 = arith.constant 0 : i64
      %l8 = simulation.logic.constant 5 : i8, 0 : i8 : !simulation.logic<8>
      %hl = simulation.ref.load %ql : !simulation.ref<!ql> -> !ql
      %r0 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i0 = simulation.logic.insert %l8 into %r0 at 60 : (!simulation.logic<160>, !simulation.logic<8>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %i0 : (!ql, i64, !simulation.logic<160>) -> ()
      %r1 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i1 = simulation.logic.insert %l8 into %r1 at 64 : (!simulation.logic<160>, !simulation.logic<8>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %i1 : (!ql, i64, !simulation.logic<160>) -> ()
      simulation.return
    }
  }
}

// -----

// Dynamic index conservatively widens to the whole container and overlaps a
// constant index; mutually exclusive branches on the same index are not
// repeated.
// CHECK-LABEL: activation @dynamic_overlap valid=1
// CHECK: may-write s0[0,64)
// CHECK-NEXT: repeated s0[0,64)
// CHECK-NEXT: element-may s0[0,64):*
// CHECK-NEXT: element-repeated s0[0,64):*
// CHECK-LABEL: activation @exclusive_branches valid=1
// CHECK: may-write s0[0,64)
// CHECK-NEXT: repeated{{$}}
// CHECK-NEXT: element-may s0[0,64):0
// CHECK-NEXT: element-repeated{{$}}
!q = !simulation.queue<i8, 0>
module {
  simulation.design @dynamic_and_branches {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 function hierarchy "dynamic_overlap"
    simulation.code_unit.decl 2 in 0 function hierarchy "exclusive_branches"
    simulation.func @dynamic_overlap(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!q>
      %idxRef = simulation.context.storage %ctx[1] : !simulation.ref<i64>
      %c0 = arith.constant 0 : i64
      %v1 = arith.constant 1 : i8
      %v2 = arith.constant 2 : i8
      %h = simulation.ref.load %q : !simulation.ref<!q> -> !q
      simulation.container.write %h, %c0, %v1 : (!q, i64, i8) -> ()
      %dyn = simulation.ref.load %idxRef : !simulation.ref<i64> -> i64
      simulation.container.write %h, %dyn, %v2 : (!q, i64, i8) -> ()
      simulation.return
    }
    simulation.func @exclusive_branches(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !simulation.ref<!q>
      %enRef = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = arith.constant 1 : i8
      %v2 = arith.constant 2 : i8
      %h = simulation.ref.load %q : !simulation.ref<!q> -> !q
      %en = simulation.ref.load %enRef : !simulation.ref<i1> -> i1
      cf.cond_br %en, ^t, ^f
    ^t:
      simulation.container.write %h, %c0, %v1 : (!q, i64, i8) -> ()
      cf.br ^done
    ^f:
      simulation.container.write %h, %c0, %v2 : (!q, i64, i8) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }
  }
}
