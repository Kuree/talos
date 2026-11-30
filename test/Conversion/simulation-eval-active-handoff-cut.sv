// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=2 stop-after=lowering' -o - | FileCheck %s --check-prefix=BODY
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval sim-opt-level=2 timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// A writes evict before it reads dirty, which B computes from evict, so
// Active re-arm interleaving cuts A in source order: A's statements before the
// cut run, B runs, and then A's remaining statements (IEEE 1800-2023 4.6(a),
// 4.7). The generated evaluator runs both parts of A as eval bodies of their
// own owners, ranked around B's. The value of q that A read before the cut
// crosses it in invisible design storage, as in the coroutine frame.
module top;
  bit clk;
  logic [3:0] q, d_a, d_b;
  logic evict, dirty, x, y;
  always @(posedge clk) q <= q + d_a + d_b;
  always_comb begin
    d_a = q;
    evict = 1'b0;
    if (x) evict = 1'b1;
    if (dirty) d_a = d_a + 4'd1;
  end
  always_comb begin
    d_b = q;
    dirty = 1'b0;
    if (evict) d_b = 4'd0;
    if (y) dirty = 1'b1;
  end
endmodule

// BODY: simulation.storage.decl [[SUSPENDED:[0-9]+]] in {{[0-9]+}} : i1 design <{observability = 0 : i32}> {simulation.internal_state}
// BODY-NEXT: simulation.storage.decl [[SAVED:[0-9]+]] in {{[0-9]+}} : !simulation.packed_array<3 : 0 x !simulation.logic<1>> design <{observability = 0 : i32}> {simulation.internal_state}
// BODY: simulation.func private @{{unit_[0-9]+}}(
// BODY-SAME: schedule.eval.body = @[[FIRST:[A-Za-z0-9_.]+]], schedule.eval.handoff_bodies = [@[[NEXT:[A-Za-z0-9_.]+]]]
// BODY: simulation.suspend.delay {{.*}}site{{.*}}> {schedule.active_preemption_after = [@{{unit_[0-9]+}}], schedule.eval.handoff_body = @[[NEXT]]
// BODY: simulation.func private @[[FIRST]](
// BODY: %[[FLAG:.*]] = simulation.context.storage %arg0{{\[}}[[SUSPENDED]]{{\]}} : !simulation.ref<i1>
// BODY-NEXT: %[[WAITING:.*]] = simulation.ref.load %[[FLAG]]
// BODY-NEXT: cf.cond_br %[[WAITING]], ^[[IDLE:bb[0-9]+]], ^bb1
// BODY: ^bb1:
// BODY-NEXT: %[[Q:.*]] = simulation.ref.load %arg1
// BODY: %[[SLOT:.*]] = simulation.context.storage %arg0{{\[}}[[SAVED]]{{\]}}
// BODY-NEXT: simulation.ref.store %[[Q]] to %[[SLOT]]
// BODY: %[[MARK:.*]] = simulation.context.storage %arg0{{\[}}[[SUSPENDED]]{{\]}}
// BODY-NEXT: simulation.ref.store %true to %[[MARK]]
// BODY-NEXT: simulation.return {schedule.eval.handoff_continuation = @[[NEXT]]}
// BODY: ^[[IDLE]]:
// BODY-NEXT: simulation.return{{$}}
// BODY: simulation.func private @[[NEXT]](
// BODY: %[[RESTORE:.*]] = simulation.context.storage %arg0{{\[}}[[SAVED]]{{\]}}
// BODY-NEXT: %[[OLD:.*]] = simulation.ref.load %[[RESTORE]]
// BODY: %[[CLEAR:.*]] = simulation.context.storage %arg0{{\[}}[[SUSPENDED]]{{\]}}
// BODY-NEXT: simulation.ref.store %false{{.*}} to %[[CLEAR]]
// BODY-NEXT: simulation.return {schedule.eval.handoff_end = @[[FIRST]]}
// BODY: simulation.packed.flatten %[[OLD]]
// BODY-NOT: schedule.eval.handoff_continuation

// PLAN: talos eval handoff selection: actor=[[ACTOR:[0-9]+]] owners=[[ENTRY:[0-9]+]],[[OTHER:[0-9]+]],[[RESUME:[0-9]+]]{{$}}
// PLAN: talos eval owner: bit=[[ENTRY]] actor=[[ACTOR]] {{.*}} group=-
// PLAN-NEXT: talos eval owner: bit=[[OTHER]] {{.*}} group=-
// PLAN-NEXT: talos eval owner: bit=[[RESUME]] actor=[[ACTOR]] {{.*}} group=-
