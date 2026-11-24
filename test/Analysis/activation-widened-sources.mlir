// RUN: talos-opt %s --split-input-file --test-talos-replicate --test-talos-activation-memory='values=true' -o /dev/null 2>&1 | FileCheck %s

// A widened lane relation keeps only its source ranges, so a join into one
// unites the source ranges its links carry. Here 300 one-bit roots widen the
// loop value. The xor's links are all-to-all and the insert reads two base
// windows of the xor, [0,75) and [225,300); every relation of the xor covers
// both windows, so each link takes all of the xor's sources, once. The
// reloaded output is an identity source, whose relations are projected per
// link. The stored result depends on the reloaded output, the trip count and
// each of the 300 roots s3..s302 once.
!b = !simulation.logic<1>
!w = !simulation.logic<300>
!h = !simulation.logic<150>
module {
  simulation.design @widened_sources {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !w design
    simulation.storage.decl 1 in 0 : !w design
    simulation.storage.decl 2 in 0 : i16 design
    simulation.storage.decl 3 in 0 : !b design {test.replicate = 300 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.code_unit.decl 1 in 0 function hierarchy "mix"

    // CHECK-LABEL: activation @mix valid=1 complete=1
    // CHECK: values valid=1
    // CHECK: output s0[0,1) s3[0,1){{$}}
    // CHECK: output s0[299,300) s302[0,1){{$}}
    // CHECK: output s1[0,300) s1[0,300) s2[0,16) s3[0,1) s4[0,1) s5[0,1) {{(s[0-9]+\[0,1\) ){150}(s[0-9]+\[0,1\) ){144}s300}}[0,1) s301[0,1) s302[0,1){{$}}
    simulation.func @mix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 1 : i64} {
      %tmp = simulation.context.storage %ctx[0] : !simulation.ref<!w>
      %out = simulation.context.storage %ctx[1] : !simulation.ref<!w>
      %count = simulation.context.storage %ctx[2] : !simulation.ref<i16>
      %bit = simulation.context.storage %ctx[3] {test.replicate = 300 : i64, test.replicate_stride = {id = 1 : i64}} : !simulation.ref<!b>
      %v = simulation.ref.load %bit {test.replicate = 300 : i64} : !simulation.ref<!b> -> !b
      %slot = simulation.ref.extract %tmp from 0 {test.replicate = 300 : i64, test.replicate_stride = {low_bit = 1 : i64}} : !simulation.ref<!w> -> !simulation.ref<!b>
      simulation.ref.store %v to %slot {test.replicate = 300 : i64} : !b, !simulation.ref<!b>
      %all = simulation.ref.load %tmp : !simulation.ref<!w> -> !w
      %trips = simulation.ref.load %count : !simulation.ref<i16> -> i16
      %zero = arith.constant 0 : i16
      %one = arith.constant 1 : i16
      cf.br ^loop(%trips, %all : i16, !w)
    ^loop(%left: i16, %cur: !w):
      %done = arith.cmpi eq, %left, %zero : i16
      cf.cond_br %done, ^exit, ^body
    ^body:
      %m = simulation.logic.binary xor %cur, %all : !w
      %lo = simulation.logic.extract %m from 0 : !w -> !h
      %sw = simulation.logic.insert %lo into %m at 75 : (!w, !h) -> !w
      %next = arith.subi %left, %one : i16
      %odd = arith.trunci %left : i16 to i1
      cf.cond_br %odd, ^loop(%next, %sw : i16, !w), ^reload
    ^reload:
      %fresh = simulation.ref.load %out : !simulation.ref<!w> -> !w
      cf.br ^loop(%next, %fresh : i16, !w)
    ^exit:
      simulation.ref.store %cur to %out : !w, !simulation.ref<!w>
      simulation.return
    }
  }
}

// -----

// A link reads only the relations its window overlaps. %lanes carries the
// 150 roots X (odd s5..s303) in lane 0 and the two-bit y (s4) in lane 1, in
// relations of different lanes. %mixed replaces lane 1 with the reduction of
// the 150 roots W (even s6..s304) and widens; its base link reads lane 0 of
// %lanes alone, which does not overlap y's relation. The stored result
// depends on the trip count and on every X and W root, but not on y.
!b = !simulation.logic<1>
!q = !simulation.logic<2>
!w = !simulation.logic<150>
module {
  simulation.design @narrow_window {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !w design
    simulation.storage.decl 1 in 0 : !w design
    simulation.storage.decl 2 in 0 : !q design
    simulation.storage.decl 3 in 0 : i16 design
    simulation.storage.decl 4 in 0 : !q design
    simulation.storage.decl 5 in 0 : !b design {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}}
    simulation.storage.decl 6 in 0 : !b design {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}}
    simulation.code_unit.decl 1 in 0 function hierarchy "narrow"

    // CHECK-LABEL: activation @narrow valid=1
    // CHECK: values valid=1
    // CHECK: output s2[0,2) s3[0,16) s5[0,1) s6[0,1) s7[0,1) {{(s[0-9]+\[0,1\) ){150}(s[0-9]+\[0,1\) ){144}s302}}[0,1) s303[0,1) s304[0,1){{$}}
    simulation.func @narrow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 1 : i64} {
      %tmpX = simulation.context.storage %ctx[0] : !simulation.ref<!w>
      %tmpW = simulation.context.storage %ctx[1] : !simulation.ref<!w>
      %out = simulation.context.storage %ctx[2] : !simulation.ref<!q>
      %count = simulation.context.storage %ctx[3] : !simulation.ref<i16>
      %yref = simulation.context.storage %ctx[4] : !simulation.ref<!q>
      %xbit = simulation.context.storage %ctx[5] {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}} : !simulation.ref<!b>
      %wbit = simulation.context.storage %ctx[6] {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}} : !simulation.ref<!b>
      %xslot = simulation.ref.extract %tmpX from 0 {test.replicate = 150 : i64, test.replicate_stride = {low_bit = 1 : i64}} : !simulation.ref<!w> -> !simulation.ref<!b>
      %wslot = simulation.ref.extract %tmpW from 0 {test.replicate = 150 : i64, test.replicate_stride = {low_bit = 1 : i64}} : !simulation.ref<!w> -> !simulation.ref<!b>
      %xv = simulation.ref.load %xbit {test.replicate = 150 : i64} : !simulation.ref<!b> -> !b
      %wv = simulation.ref.load %wbit {test.replicate = 150 : i64} : !simulation.ref<!b> -> !b
      simulation.ref.store %xv to %xslot {test.replicate = 150 : i64} : !b, !simulation.ref<!b>
      simulation.ref.store %wv to %wslot {test.replicate = 150 : i64} : !b, !simulation.ref<!b>
      %x = simulation.ref.load %tmpX : !simulation.ref<!w> -> !w
      %w = simulation.ref.load %tmpW : !simulation.ref<!w> -> !w
      %y = simulation.ref.load %yref : !simulation.ref<!q> -> !q
      %ys = simulation.logic.binary add %y, %y : !q
      %rw = simulation.logic.reduction xor %w : !w -> !b
      %trips = simulation.ref.load %count : !simulation.ref<i16> -> i16
      %zero = arith.constant 0 : i16
      %one = arith.constant 1 : i16
      cf.br ^loop(%trips, %x : i16, !w)
    ^loop(%left: i16, %acc: !w):
      %done = arith.cmpi eq, %left, %zero : i16
      cf.cond_br %done, ^exit, ^body
    ^body:
      %acc2 = simulation.logic.binary xor %acc, %x : !w
      %rx = simulation.logic.reduction xor %acc2 : !w -> !b
      %lanes = simulation.logic.insert %rx into %ys at 0 : (!q, !b) -> !q
      %mixed = simulation.logic.insert %rw into %lanes at 1 : (!q, !b) -> !q
      simulation.ref.store %mixed to %out : !q, !simulation.ref<!q>
      %next = arith.subi %left, %one : i16
      cf.br ^loop(%next, %acc2 : i16, !w)
    ^exit:
      simulation.return
    }
  }
}

// -----

// The same with the lanes swapped: %lanes carries y (s4) in lane 0 and the X
// roots in lane 1, and %mixed replaces lane 0, so its base link reads lane 1
// of %lanes alone, which starts after y's relation ends.
!b = !simulation.logic<1>
!q = !simulation.logic<2>
!w = !simulation.logic<150>
module {
  simulation.design @narrow_window_high {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !w design
    simulation.storage.decl 1 in 0 : !w design
    simulation.storage.decl 2 in 0 : !q design
    simulation.storage.decl 3 in 0 : i16 design
    simulation.storage.decl 4 in 0 : !q design
    simulation.storage.decl 5 in 0 : !b design {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}}
    simulation.storage.decl 6 in 0 : !b design {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}}
    simulation.code_unit.decl 1 in 0 function hierarchy "narrow_high"

    // CHECK-LABEL: activation @narrow_high valid=1
    // CHECK: values valid=1
    // CHECK: output s2[0,2) s3[0,16) s5[0,1) s6[0,1) s7[0,1) {{(s[0-9]+\[0,1\) ){150}(s[0-9]+\[0,1\) ){144}s302}}[0,1) s303[0,1) s304[0,1){{$}}
    simulation.func @narrow_high(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 8 : i32, code_unit_id = 1 : i64} {
      %tmpX = simulation.context.storage %ctx[0] : !simulation.ref<!w>
      %tmpW = simulation.context.storage %ctx[1] : !simulation.ref<!w>
      %out = simulation.context.storage %ctx[2] : !simulation.ref<!q>
      %count = simulation.context.storage %ctx[3] : !simulation.ref<i16>
      %yref = simulation.context.storage %ctx[4] : !simulation.ref<!q>
      %xbit = simulation.context.storage %ctx[5] {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}} : !simulation.ref<!b>
      %wbit = simulation.context.storage %ctx[6] {test.replicate = 150 : i64, test.replicate_stride = {id = 2 : i64}} : !simulation.ref<!b>
      %xslot = simulation.ref.extract %tmpX from 0 {test.replicate = 150 : i64, test.replicate_stride = {low_bit = 1 : i64}} : !simulation.ref<!w> -> !simulation.ref<!b>
      %wslot = simulation.ref.extract %tmpW from 0 {test.replicate = 150 : i64, test.replicate_stride = {low_bit = 1 : i64}} : !simulation.ref<!w> -> !simulation.ref<!b>
      %xv = simulation.ref.load %xbit {test.replicate = 150 : i64} : !simulation.ref<!b> -> !b
      %wv = simulation.ref.load %wbit {test.replicate = 150 : i64} : !simulation.ref<!b> -> !b
      simulation.ref.store %xv to %xslot {test.replicate = 150 : i64} : !b, !simulation.ref<!b>
      simulation.ref.store %wv to %wslot {test.replicate = 150 : i64} : !b, !simulation.ref<!b>
      %x = simulation.ref.load %tmpX : !simulation.ref<!w> -> !w
      %w = simulation.ref.load %tmpW : !simulation.ref<!w> -> !w
      %y = simulation.ref.load %yref : !simulation.ref<!q> -> !q
      %ys = simulation.logic.binary add %y, %y : !q
      %rw = simulation.logic.reduction xor %w : !w -> !b
      %trips = simulation.ref.load %count : !simulation.ref<i16> -> i16
      %zero = arith.constant 0 : i16
      %one = arith.constant 1 : i16
      cf.br ^loop(%trips, %x : i16, !w)
    ^loop(%left: i16, %acc: !w):
      %done = arith.cmpi eq, %left, %zero : i16
      cf.cond_br %done, ^exit, ^body
    ^body:
      %acc2 = simulation.logic.binary xor %acc, %x : !w
      %rx = simulation.logic.reduction xor %acc2 : !w -> !b
      %lanes = simulation.logic.insert %rx into %ys at 1 : (!q, !b) -> !q
      %mixed = simulation.logic.insert %rw into %lanes at 0 : (!q, !b) -> !q
      simulation.ref.store %mixed to %out : !q, !simulation.ref<!q>
      %next = arith.subi %left, %one : i16
      cf.br ^loop(%next, %acc2 : i16, !w)
    ^exit:
      simulation.return
    }
  }
}
