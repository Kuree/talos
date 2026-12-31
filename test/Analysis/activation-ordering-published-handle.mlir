// RUN: talos-opt %s --test-talos-activation-memory="ordering elements" 2>&1 | FileCheck %s

// Forward container-handle alias tracking follows publication of freshly
// allocated handles across direct reuse, CFG merges, and owned clones, while
// keeping truly unpublished private containers free of design writes.

!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
!aa = !simulation.assoc_array<!simulation.string, i8, false, false>
!aaref = !simulation.ref<!aa>

module attributes {llvm.data_layout = "e-i64:64"} {
  simulation.design @published_handles {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !aa design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.published_queue"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.reloaded_queue"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.published_via_phi_assoc"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "t.published_via_owned_clone"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "t.private_only"

    // CHECK-LABEL: activation @published_queue valid=1 complete=1
    // CHECK: may-write s0[0,64)
    // CHECK: repeated s0[0,64)
    // CHECK: element-repeated s0[0,64):0
    simulation.func @published_queue(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      %new = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 1 : i64}> : (i64) -> !q
      simulation.ref.store %new to %q : !q, !qref
      simulation.container.write %new, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^done
    ^set:
      simulation.container.write %new, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }

    // CHECK-LABEL: activation @reloaded_queue valid=1 complete=1
    // CHECK: may-write s0[0,64)
    // CHECK: repeated s0[0,64)
    // CHECK: element-repeated s0[0,64):0
    simulation.func @reloaded_queue(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      %new = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 1 : i64}> : (i64) -> !q
      simulation.ref.store %new to %q : !q, !qref
      %h0 = simulation.ref.load %q : !qref -> !q
      simulation.container.write %h0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^done
    ^set:
      %h1 = simulation.ref.load %q : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^done
    ^done:
      simulation.return
    }

    // CHECK-LABEL: activation @published_via_phi_assoc valid=1 complete=1
    // CHECK: repeated s1[0,64)
    // CHECK: element-repeated s1[0,64):"k"
    simulation.func @published_via_phi_assoc(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %aa = simulation.context.storage %ctx[1] : !aaref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %k = simulation.string.literal "k"
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      %new = simulation.assoc.create <{alignment = 1 : i64, bit_width = 8 : i64, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, key_kind = #simulation.assoc_key_kind<string>, key_width = 0 : i64, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 2 : i64, value_size = 1 : i64}> : () -> !aa
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^left, ^right
    ^left:
      cf.br ^merge(%new : !aa)
    ^right:
      %cur = simulation.ref.load %aa : !aaref -> !aa
      cf.br ^merge(%cur : !aa)
    ^merge(%alias: !aa):
      simulation.ref.store %alias to %aa : !aa, !aaref
      simulation.assoc.write %new, %k, %v2 : (!aa, !simulation.string, i8) -> ()
      simulation.assoc.write %new, %k, %v11 : (!aa, !simulation.string, i8) -> ()
      simulation.return
    }

    // CHECK-LABEL: activation @published_via_owned_clone valid=1 complete=1
    // CHECK: repeated s0[0,64)
    // CHECK: element-repeated s0[0,64):0
    simulation.func @published_via_owned_clone(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      %priv = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 1 : i64}> : (i64) -> !q
      simulation.container.write %priv, %c0, %v2 : (!q, i64, i8) -> ()
      %cur = simulation.ref.load %q : !qref -> !q
      %cl = simulation.container.clone %priv, %cur <{owned}> : (!q, !q) -> !q
      simulation.ref.store %cl to %q : !q, !qref
      simulation.container.write %priv, %c0, %v11 : (!q, i64, i8) -> ()
      simulation.return
    }

    // CHECK-LABEL: activation @private_only valid=1 complete=1
    // CHECK-NEXT: live-in{{$}}
    // CHECK-NEXT: must-write{{$}}
    // CHECK-NEXT: may-write{{$}}
    // CHECK-NEXT: repeated{{$}}
    // CHECK-NEXT: element-may{{$}}
    // CHECK-NEXT: element-repeated{{$}}
    simulation.func @private_only(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      %priv = simulation.container.create %c0 <{alignment = 1 : i64, bit_width = 8 : i64, bound = -1 : i64, container_kind = #simulation.container_kind<queue>, element_flags = #simulation.element_flags<none>, element_kind = #simulation.element_kind<bits>, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 1 : i64, value_size = 1 : i64}> : (i64) -> !q
      simulation.container.write %priv, %c0, %v2 : (!q, i64, i8) -> ()
      simulation.container.write %priv, %c0, %v11 : (!q, i64, i8) -> ()
      simulation.return
    }
  }
}
