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
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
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
      simulation.display %ctx to %stdout(%format, %shown) newline = true radix = <binary> flags = [0, 0] <{scope = "loop.first"}> : !simulation.bytes, !bit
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
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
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
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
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
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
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

// A deferred assertion report (16.4.1) is queued with captured values and
// reported in the Observed region, and the resumption's own report flush
// (16.4.2) only advances the process's epoch: neither stops the plan, even
// with the epoch reference forwarded through block arguments. The flush stays
// on the edge from the original event control and on the re-run after the
// handoff, which resumes the always_comb on a change of its inputs (16.4.2).
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=0 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// LOWER-LABEL: design @deferred_report_comb
// LOWER-LABEL: simulation.func @first(
// LOWER: {{^ +}}^[[FLUSH:bb[0-9]+]](%[[EPOCH:[0-9]+]]: !simulation.ref<i32>
// LOWER-NEXT: simulation.ref.load %[[EPOCH]]
// LOWER: arith.andi
// LOWER: simulation.assert.deferred_enqueue 7
// LOWER: simulation.spawn @report
// LOWER: simulation.suspend.delay
// LOWER-NOT: simulation.ref.store
// LOWER: cf.cond_br %{{.*}}, ^[[FLUSH]](
// LOWER: simulation.suspend.any {{.*}} to ^[[FLUSH]] <{
!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @deferred_report_comb {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "loop.first"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "loop.second"
    simulation.code_unit.decl 3 in 0 fork hierarchy "loop.report"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @first(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @second(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %request = simulation.context.storage %ctx[0] : !ref
      %select = simulation.context.storage %ctx[1] : !ref
      %feedback = simulation.context.storage %ctx[2] : !ref
      %enable = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %choose = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %epoch = simulation.context.storage %ctx[5] : !simulation.ref<i32>
      %zero = simulation.logic.constant false, false : !bit
      %one = simulation.logic.constant true, false : !bit
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      cf.br ^body(%epoch : !simulation.ref<i32>)
    ^flush(%resumed: !simulation.ref<i32>):
      %old = simulation.ref.load %resumed : !simulation.ref<i32> -> i32
      %low = arith.andi %old, %c1 : i32
      %pending = arith.cmpi ne, %low, %c0 : i32
      cf.cond_br %pending, ^bump(%resumed : !simulation.ref<i32>), ^body(%resumed : !simulation.ref<i32>)
    ^bump(%flushed: !simulation.ref<i32>):
      %next = arith.addi %old, %c1 : i32
      simulation.ref.store %next to %flushed : i32, !simulation.ref<i32>
      cf.br ^body(%flushed : !simulation.ref<i32>)
    ^body(%queue: !simulation.ref<i32>):
      simulation.ref.store %zero to %request : !bit, !ref
      simulation.ref.store %zero to %select : !bit, !ref
      %ticket = simulation.assert.deferred_enqueue 7 {simulation.deferred_epoch_storage = 5 : i64}
      %was = simulation.ref.load %queue : !simulation.ref<i32> -> i32
      %armed = arith.ori %was, %c1 : i32
      simulation.ref.store %armed to %queue : i32, !simulation.ref<i32>
      %reporter = simulation.spawn @report(%ctx, %ticket, %armed) : !simulation.context, i64, i32 -> !simulation.process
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
      simulation.suspend.any %enable, %choose, %feedback, %queue edges [0, 0, 0] to ^flush : !simulation.ref<i1>, !simulation.ref<i1>, !ref, !simulation.ref<i32>
    }
    simulation.func private @report(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ticket: i64 {simulation.capture_kind = 1 : i32}, %captured: i32 {simulation.capture_kind = 1 : i32}) <{entry_kind = 13 : i32, code_unit_id = 3 : i64, home_region = 16 : i32}> {
      %epoch = simulation.context.storage %ctx[5] : !simulation.ref<i32>
      %mature = simulation.assert.deferred_mature %ticket : i64
      %current = simulation.ref.load %epoch : !simulation.ref<i32> -> i32
      %same = arith.cmpi eq, %current, %captured : i32
      %valid = arith.andi %mature, %same : i1
      cf.cond_br %valid, ^report, ^done
    ^report:
      %text = simulation.bytes.constant "deferred report"
      %stdout = arith.constant -2147483647 : i32
      simulation.display %ctx to %stdout(%text) newline = true radix = <decimal> flags = [0] <{scope = "loop.report"}> : !simulation.bytes
      cf.br ^done
    ^done:
      simulation.return
    }
    simulation.func @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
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

// The pulse guards read nets. A net read is an input bit like a variable
// load; with writable VPI even a net with one driver keeps its read (IEEE
// 1800-2023 38.34), so the guard proof must not depend on its forwarding.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=0 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// LOWER-LABEL: design @net_guards
// LOWER-LABEL: simulation.func @buffer(
// LOWER: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@tx], schedule.active_preemption_rearm}
// LOWER-LABEL: simulation.func @tx(
// LOWER-NOT: simulation.suspend.delay
// LOWER: simulation.suspend.any
!ref = !simulation.ref<i1>
!net = !simulation.net<i1>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @net_guards {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : i1 design
    simulation.net.decl 1 in 0 : i1 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.buffer"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.tx"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @buffer(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @tx(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @buffer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %send = simulation.context.net %ctx[0] : !net
      %dirty = simulation.context.storage %ctx[0] : !ref
      %evict = simulation.context.storage %ctx[1] : !ref
      %next = simulation.context.storage %ctx[2] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %dirty : i1, !ref
      %e = simulation.ref.load %evict : !ref -> i1
      %ne = arith.xori %e, %true : i1
      simulation.ref.store %ne to %next : i1, !ref
      %s = simulation.net.read %send : !net -> i1
      cf.cond_br %s, ^set, ^join
    ^set:
      simulation.ref.store %true to %dirty : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %evict, %send edges [0, 0] to ^body : !ref, !net
    }
    simulation.func @tx(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %ret = simulation.context.net %ctx[1] : !net
      %dirty = simulation.context.storage %ctx[0] : !ref
      %evict = simulation.context.storage %ctx[1] : !ref
      %next = simulation.context.storage %ctx[3] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %evict : i1, !ref
      %d = simulation.ref.load %dirty : !ref -> i1
      simulation.ref.store %d to %next : i1, !ref
      %r = simulation.net.read %ret : !net -> i1
      cf.cond_br %r, ^set, ^join
    ^set:
      simulation.ref.store %true to %evict : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %dirty, %ret edges [0, 0] to ^body : !ref, !net
    }
  }
}
