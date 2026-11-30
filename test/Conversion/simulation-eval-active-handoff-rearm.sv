// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=2 stop-after=lowering' -o - | FileCheck %s --check-prefix=BODY
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=2 timing=true' --mlir-print-ir-after=materialize-native-processes -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// The two always_comb blocks form a process-level cycle without a bit-level
// one: A reads dirty before it writes evict, and B reads evict and writes
// dirty. Active re-arm interleaving runs A whole, hands off to B, and then
// rechecks A's inputs (IEEE 1800-2023 4.7, 9.2.2.2). The generated evaluator
// realizes the handoff itself. A's first eval body saves the inputs it read
// in invisible design storage, marks A suspended and readies the owner of the
// continuation, which runs after B: the owners of the selection keep the
// runtime's rank order. While A is suspended its event control does not
// wait (4.5, 9.4.2): the first body ignores a wake, and the continuation
// discards A's pending wakes once A waits again. A changed input repeats the
// body and the handoff to the same continuation, whose owner is consumed
// before it runs. Resuming at the handoff flushes no deferred report
// (16.4.2).
module top;
  logic [3:0] q, d_a, d_b;
  logic evict, dirty, x, y;
  always_comb begin
    d_a = q;
    if (dirty) d_a = d_a + 4'd1;
    evict = 1'b0;
    if (x) evict = 1'b1;
  end
  always_comb begin
    d_b = q;
    if (evict) d_b = 4'd0;
    dirty = 1'b0;
    if (y | evict) dirty = 1'b1;
  end
endmodule

// BODY: simulation.storage.decl [[SUSPENDED:[0-9]+]] in {{[0-9]+}} : i1 design <{observability = 0 : i32}> {simulation.internal_state}
// BODY-NEXT: simulation.storage.decl [[SAVED:[0-9]+]] in {{[0-9]+}} : !simulation.logic<4> design <{observability = 0 : i32}> {simulation.internal_state}
// BODY: simulation.func private @{{unit_[0-9]+}}(
// BODY-SAME: schedule.eval.body = @[[FIRST:[A-Za-z0-9_.]+]], schedule.eval.handoff_bodies = [@[[NEXT:[A-Za-z0-9_.]+]]]
// BODY: simulation.suspend.delay {{.*}}schedule.active_preemption_rearm, schedule.eval.handoff_body = @[[NEXT]]
// BODY: simulation.func private @[[FIRST]](
// BODY: %[[FLAG:.*]] = simulation.context.storage %arg0{{\[}}[[SUSPENDED]]{{\]}} : !simulation.ref<i1>
// BODY-NEXT: %[[WAITING:.*]] = simulation.ref.load %[[FLAG]]
// BODY-NEXT: cf.cond_br %[[WAITING]], ^[[IDLE:bb[0-9]+]], ^bb1
// BODY: simulation.context.storage %arg0{{\[}}[[SAVED]]{{\]}} : !simulation.ref<!simulation.logic<4>>
// BODY: %[[MARK:.*]] = simulation.context.storage %arg0{{\[}}[[SUSPENDED]]{{\]}}
// BODY-NEXT: simulation.ref.store %true to %[[MARK]]
// BODY-NEXT: simulation.return {schedule.eval.handoff_continuation = @[[NEXT]]}
// BODY: ^[[IDLE]]:
// BODY-NEXT: simulation.return{{$}}
// BODY: simulation.func private @[[NEXT]](
// BODY: %[[SLOT:.*]] = simulation.context.storage %arg0{{\[}}[[SAVED]]{{\]}}
// BODY-NEXT: %[[OLD:.*]] = simulation.ref.load %[[SLOT]]
// BODY: simulation.logic.compare case_ne %{{.*}}, %[[OLD]]
// BODY: %[[CLEAR:.*]] = simulation.context.storage %arg0{{\[}}[[SUSPENDED]]{{\]}}
// BODY-NEXT: simulation.ref.store %false{{.*}} to %[[CLEAR]]
// BODY-NEXT: simulation.return {schedule.eval.handoff_end = @[[FIRST]]}
// BODY: simulation.ref.store %true to
// BODY-NEXT: simulation.return {schedule.eval.handoff_continuation = @[[NEXT]]}

// PLAN: talos eval handoff selection: actor=[[ACTOR:[0-9]+]] owners=[[ENTRY:[0-9]+]],[[PEER:[0-9]+]],[[RESUME:[0-9]+]]{{$}}
// PLAN: talos eval handoff exits: wakes={{[1-9][0-9]*}} discards={{[1-9][0-9]*}}
// PLAN: talos eval owner: bit=[[ENTRY]] actor=[[ACTOR]] {{.*}} group=-
// PLAN-NEXT: talos eval owner: bit=[[PEER]] {{.*}} group=-
// PLAN-NEXT: talos eval owner: bit=[[RESUME]] actor=[[ACTOR]] continuation=[[CONTINUATION:[0-9]+]] {{.*}} group=-
// PLAN: llvm.func @__talos_direct_fragment_[[ACTOR]]_[[CONTINUATION]].__talos_execute({{.*}}schedule.eval.handoff_owner
