// RUN: talos-opt %s --test-talos-activation-memory="ordering elements" 2>&1 | FileCheck %s --check-prefix=MEM
// RUN: talos-opt %s --test-talos-activation-regions="ordering" 2>&1 | FileCheck %s --check-prefix=REG

// Ordering analysis covers dynamic-array container.size checks, conditional
// repeated writes, whole-container container.clone + assoc.set_default,
// always_latch, always @* (both initial-wait and armed_combinational), and
// condition-free change suspend.observe with read-only observers.

!da = !simulation.dynamic_array<i8>
!daref = !simulation.ref<!da>
!aa = !simulation.assoc_array<!simulation.string, i64, false, false>
!aaref = !simulation.ref<!aa>
!u = !simulation.unpacked_union<fields = [#simulation.field<name = "data", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "other", type = !simulation.logic<160>, ordinal = 1, packedOffset = 0>], isTagged = false>
!uq = !simulation.queue<!u, 0>
!uqref = !simulation.ref<!uq>

module attributes {llvm.data_layout = "e-i64:64"} {
  simulation.design @finding4_analysis {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !da design
    simulation.storage.decl 1 in 0 : !aa design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : !uq design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.da_cond"
    simulation.code_unit.decl 2 in 0 always_latch hierarchy "t.aa_whole_latch"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.star_unarmed"
    simulation.code_unit.decl 4 in 0 always hierarchy "t.star_armed"
    simulation.code_unit.decl 5 in 0 observer hierarchy "t.obs_eval"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "t.observe_union"

    // MEM-LABEL: activation @da_cond valid=1 complete=0
    // MEM: element-repeated s0[0,64):0
    // REG-LABEL: regions @da_cond valid=1
    simulation.func @da_cond(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %da = simulation.context.storage %ctx[0] : !daref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^do, ^wait
    ^do:
      %h0 = simulation.ref.load %da : !daref -> !da
      %sz0 = simulation.container.size %h0 : (!da) -> i64
      %ok0 = arith.cmpi ugt, %sz0, %c0 : i64
      cf.cond_br %ok0, ^w0, ^wait
    ^w0:
      simulation.container.write %h0, %c0, %v2 : (!da, i64, i8) -> ()
      %h1 = simulation.ref.load %da : !daref -> !da
      %sz1 = simulation.container.size %h1 : (!da) -> i64
      %ok1 = arith.cmpi ugt, %sz1, %c0 : i64
      cf.cond_br %ok1, ^w1, ^wait
    ^w1:
      simulation.container.write %h1, %c0, %v11 : (!da, i64, i8) -> ()
      cf.br ^wait
    ^wait:
      %w = simulation.managed.watch element %da element [0, 0, 8] : !daref
      simulation.suspend.any %en, %w, %da edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !daref
    }

    // MEM-LABEL: activation @aa_whole_latch valid=1 complete=1
    // MEM: element-repeated s1[0,64):"k"
    // REG-LABEL: regions @aa_whole_latch valid=1
    simulation.func @aa_whole_latch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 2 : i64}> {
      %aa = simulation.context.storage %ctx[1] : !aaref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %v2 = arith.constant 2 : i64
      %v0 = arith.constant 0 : i64
      %v11 = arith.constant 11 : i64
      cf.br ^body
    ^body:
      %k = simulation.string.literal "k"
      %priv = simulation.assoc.create <{alignment = 8 : i64, bit_width = 64 : i64, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, key_kind = #simulation.assoc_key_kind<string>, key_width = 0 : i64, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 8 : i64}> : () -> !aa
      simulation.assoc.write %priv, %k, %v2 : (!aa, !simulation.string, i64) -> ()
      simulation.assoc.set_default %priv, %v0 : (!aa, i64) -> ()
      %cur = simulation.ref.load %aa : !aaref -> !aa
      %cl = simulation.container.clone %priv, %cur <{owned}> : (!aa, !aa) -> !aa
      simulation.ref.store %cl to %aa : !aa, !aaref
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h = simulation.ref.load %aa : !aaref -> !aa
      simulation.assoc.write %h, %k, %v11 : (!aa, !simulation.string, i64) -> ()
      cf.br ^wait
    ^wait:
      %w = simulation.managed.watch element %aa element [1, 0, 64, 107] : !aaref
      simulation.suspend.any %en, %w, %aa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !aaref
    }

    // REG-LABEL: regions @star_unarmed valid=1
    simulation.func @star_unarmed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %da = simulation.context.storage %ctx[0] : !daref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %en, %da edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !simulation.ref<i1>, !daref
    ^body:
      %h0 = simulation.ref.load %da : !daref -> !da
      simulation.container.write %h0, %c0, %v4 : (!da, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %da : !daref -> !da
      simulation.container.write %h1, %c0, %v13 : (!da, i64, i8) -> ()
      cf.br ^wait
    }

    // REG-LABEL: regions @star_armed valid=1
    simulation.func @star_armed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> attributes {schedule.armed_combinational} {
      %da = simulation.context.storage %ctx[0] : !daref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %arm = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^body
    ^wait:
      simulation.suspend.any %en, %da, %arm edges [0, 0, 0] to ^body {schedule.top_level_wildcard_wait} : !simulation.ref<i1>, !daref, !simulation.ref<i1>
    ^body:
      %g = simulation.ref.load %arm {schedule.arming_guard} : !simulation.ref<i1> -> i1
      cf.cond_br %g, ^run, ^wait
    ^run:
      %h0 = simulation.ref.load %da : !daref -> !da
      simulation.container.write %h0, %c0, %v4 : (!da, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %da : !daref -> !da
      simulation.container.write %h1, %c0, %v13 : (!da, i64, i8) -> ()
      cf.br ^wait
    }

    simulation.func private @obs_eval(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !uqref {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %q = simulation.ref.load %ref : !uqref -> !uq
      %mw = simulation.managed.watch container_size %q : !uq
      simulation.observer.managed_read %ctx, %mw
      %c0 = arith.constant 0 : i64
      %elem = simulation.container.read %q, %c0 : (!uq, i64) -> !u
      %true = arith.constant true
      simulation.return %true : i1
    }

    // MEM-LABEL: activation @observe_union valid=1 complete=1
    // MEM: element-repeated s3[0,64):0
    // REG-LABEL: regions @observe_union valid=1
    simulation.func @observe_union(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
      %uq = simulation.context.storage %ctx[3] : !uqref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %false = arith.constant false
      %v2 = simulation.logic.constant 2 : i160, 0 : i160 : !simulation.logic<160>
      %v11 = simulation.logic.constant 11 : i160, 0 : i160 : !simulation.logic<160>
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %uq : !uqref -> !uq
      %e0 = simulation.container.read %h0, %c0 : (!uq, i64) -> !u
      %u0 = simulation.aggregate.insert %v2 into %e0[0] : (!u, !simulation.logic<160>) -> !u
      simulation.container.write %h0, %c0, %u0 : (!uq, i64, !u) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %uq : !uqref -> !uq
      %e1 = simulation.container.read %h1, %c0 : (!uq, i64) -> !u
      %u1 = simulation.aggregate.insert %v11 into %e1[0] : (!u, !simulation.logic<160>) -> !u
      simulation.container.write %h1, %c0, %u1 : (!uq, i64, !u) -> ()
      cf.br ^wait
    ^wait:
      %hq = simulation.ref.load %uq : !uqref -> !uq
      %mw = simulation.managed.watch container_size %hq : !uq
      %obs = simulation.observer.bind @obs_eval values(%uq, %uq, %mw, %en : !uqref, !uqref, !simulation.managed_watch, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
  }
}
