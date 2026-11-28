// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' -o %t.lowered 2>&1 | FileCheck %s --check-prefix=TRACE
// RUN: FileCheck %s --check-prefix=LOWER < %t.lowered

// IEEE 1800-2023 4.7, 9.4.2: a re-arm plan keeps every body intact and only
// delays its original event control, so it applies to always_comb pulse
// cycles beyond the bare stores of activation-region fusion.

// A body that reports keeps its report in statement order before the handoff
// (4.6(a)); an ordering footprint suffices for the plan.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1
// TRACE-NEXT: talos Active re-arm interleaving realized: source-ordered cut
// LOWER-LABEL: design @reporting_comb
// LOWER-LABEL: simulation.func @first(
// LOWER: simulation.display
// LOWER-NEXT: simulation.time.constant 0
// LOWER-NEXT: simulation.suspend.delay
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @reporting_comb {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "loop.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "loop.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %request = simulation.context.storage %ctx[0] : !ref
      %select = simulation.context.storage %ctx[1] : !ref
      %feedback = simulation.context.storage %ctx[2] : !ref
      %enable = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %choose = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %zero = simulation.logic.constant false, false : !bit
      %one = simulation.logic.constant true, false : !bit
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %request : !bit, !ref
      simulation.ref.store %zero to %select : !bit, !ref
      %enabled = simulation.ref.load %enable : !simulation.ref<i1> -> i1
      cf.cond_br %enabled, ^request, ^check
    ^request:
      simulation.ref.store %one to %request : !bit, !ref
      cf.br ^check
    ^check:
      %stdout = arith.constant -2147483647 : i32
      %format = simulation.bytes.constant "request=%b"
      %shown = simulation.ref.load %request : !ref -> !bit
      simulation.display %ctx to %stdout(%format, %shown) newline = true radix = <binary> flags = [0, 0] {scope = "loop.first"} : !simulation.bytes, !bit
      %fed = simulation.ref.load %feedback : !ref -> !bit
      %fed_true = simulation.logic.is_true %fed : !bit
      cf.cond_br %fed_true, ^chosen, ^join
    ^chosen:
      %chosen = simulation.ref.load %choose : !simulation.ref<i1> -> i1
      cf.cond_br %chosen, ^select, ^join
    ^select:
      simulation.ref.store %one to %select : !bit, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %enable, %choose, %feedback edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.ref<i1>, !ref
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %request = simulation.context.storage %ctx[0] : !ref
      %feedback = simulation.context.storage %ctx[2] : !ref
      %choose = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %zero = simulation.logic.constant false, false : !bit
      %one = simulation.logic.constant true, false : !bit
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %feedback : !bit, !ref
      %requested = simulation.ref.load %request : !ref -> !bit
      %test = simulation.logic.is_true %requested : !bit
      cf.cond_br %test, ^set, ^other
    ^other:
      %chosen = simulation.ref.load %choose : !simulation.ref<i1> -> i1
      cf.cond_br %chosen, ^set, ^join
    ^set:
      simulation.ref.store %one to %feedback : !bit, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %request, %choose edges [0, 0] to ^body : !ref, !simulation.ref<i1>
    }
  }
}

// -----

// The process resumes into a block that forwards to its body, so the body's
// read of `feedback` that the source-ordered handoff would cut before is not
// a site of the resumed activation alone. The livelock is still proved, so
// the whole-body plan breaks it: `first` hands off after its complete body,
// before its original event control.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=0 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// LOWER-LABEL: design @forwarded_resume
// LOWER-LABEL: simulation.func @first(
// LOWER: simulation.suspend.delay
// LOWER-NOT: simulation.ref.store
// LOWER: simulation.suspend.any
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @forwarded_resume {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "loop.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "loop.second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32} {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 1 : i64} {
      %request = simulation.context.storage %ctx[0] : !ref
      %select = simulation.context.storage %ctx[1] : !ref
      %feedback = simulation.context.storage %ctx[2] : !ref
      %enable = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %choose = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %zero = simulation.logic.constant false, false : !bit
      %one = simulation.logic.constant true, false : !bit
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %request : !bit, !ref
      simulation.ref.store %zero to %select : !bit, !ref
      %enabled = simulation.ref.load %enable : !simulation.ref<i1> -> i1
      cf.cond_br %enabled, ^request, ^check
    ^request:
      simulation.ref.store %one to %request : !bit, !ref
      cf.br ^check
    ^check:
      %fed = simulation.ref.load %feedback : !ref -> !bit
      %fed_true = simulation.logic.is_true %fed : !bit
      cf.cond_br %fed_true, ^chosen, ^join
    ^chosen:
      %chosen = simulation.ref.load %choose : !simulation.ref<i1> -> i1
      cf.cond_br %chosen, ^select, ^join
    ^select:
      simulation.ref.store %one to %select : !bit, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %enable, %choose, %feedback edges [0, 0, 0] to ^resume : !simulation.ref<i1>, !simulation.ref<i1>, !ref
    ^resume:
      cf.br ^body
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 4 : i32, code_unit_id = 2 : i64} {
      %request = simulation.context.storage %ctx[0] : !ref
      %feedback = simulation.context.storage %ctx[2] : !ref
      %choose = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %zero = simulation.logic.constant false, false : !bit
      %one = simulation.logic.constant true, false : !bit
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %feedback : !bit, !ref
      %requested = simulation.ref.load %request : !ref -> !bit
      %test = simulation.logic.is_true %requested : !bit
      cf.cond_br %test, ^set, ^other
    ^other:
      %chosen = simulation.ref.load %choose : !simulation.ref<i1> -> i1
      cf.cond_br %chosen, ^set, ^join
    ^set:
      simulation.ref.store %one to %feedback : !bit, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %request, %choose edges [0, 0] to ^body : !ref, !simulation.ref<i1>
    }
  }
}
