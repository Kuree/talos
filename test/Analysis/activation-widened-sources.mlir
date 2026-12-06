// RUN: talos-opt %s --test-talos-replicate --test-talos-activation-memory='values=true' -o /dev/null 2>&1 | FileCheck %s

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
    simulation.func @mix(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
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
