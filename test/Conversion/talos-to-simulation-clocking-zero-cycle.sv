// RUN: talos -emit-sim %s -o - | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// IEEE 1800-2023 14.11: a ##0 continues once the clocking block event has
// occurred in this time step and otherwise suspends until it occurs; that
// event is triggered in the Observed region (14.10). A module process woken by
// the clocking event itself runs before the Observed region that follows, so
// its ##0 suspends for zero time and resumes after it, unless an earlier
// clocking event of the time step already had its block event.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[EDGE:bb[0-9]+]] {{.*}}{schedule.procedural_event_wait
// CHECK: ^[[EDGE]]:
// CHECK-NEXT: %[[PAST:.+]] = simulation.clocking_block_event.occurred posedge
// CHECK-NEXT: cf.cond_br %[[PAST]], ^[[DONE:bb[0-9]+]], ^[[WAIT:bb[0-9]+]]
// CHECK: ^[[WAIT]]:
// CHECK-NEXT: %[[ZERO:.+]] = simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %[[ZERO]] to ^[[DONE]] <{resume_region = 9 : i32
// @(cb) at the start of a procedure asks the runtime whether this time
// step's clocking block event is still to come (14.10): it waits for that one,
// for zero time, or else for the next edge. Then the event has occurred, so
// ##0 does not suspend.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: %[[PENDING3:.+]] = simulation.clocking_block_event.pending posedge
// CHECK-NEXT: cf.cond_br %[[PENDING3]], ^[[ZERO3:bb[0-9]+]], ^[[EDGE3:bb[0-9]+]]
// CHECK-NEXT: ^[[DONE3:bb[0-9]+]]:
// CHECK-NEXT: simulation.return
// CHECK: ^[[ZERO3]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[DONE3]] <{resume_region = 9 : i32
// CHECK: ^[[EDGE3]]:
// CHECK-NEXT: simulation.suspend.edge posedge %{{.+}} to ^[[DONE3]] <{resume_region = 9 : i32
// 9.4.2.3: @(cb iff en) occurs when the clocking block event does with en
// true, and en is evaluated when that event occurs, in the Observed region.
// The process resumes there to read en, waiting again while it is false, and
// then waits for zero time to resume after that region like @(cb).
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: %[[PENDING4:.+]] = simulation.clocking_block_event.pending posedge
// CHECK-NEXT: cf.cond_br %[[PENDING4]], ^[[ZERO4:bb[0-9]+]], ^[[IFFWAIT:bb[0-9]+]]
// CHECK: ^[[IFFWAIT]]: {{.*}}2 preds
// CHECK-NEXT: simulation.suspend.edge posedge %{{.+}} to ^[[CHECK4:bb[0-9]+]] <{resume_region = 17 : i32
// CHECK-NEXT: ^[[CHECK4]]:
// CHECK-NEXT: %[[EN:.+]] = simulation.ref.load %arg2 : !simulation.ref<i1> -> i1
// CHECK-NEXT: cf.cond_br %[[EN]], ^[[ENABLED4:bb[0-9]+]], ^[[IFFWAIT]]
// CHECK-NEXT: ^[[ENABLED4]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} <{resume_region = 9 : i32
// CHECK-NEXT: ^[[ZERO4]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[CHECK4]] <{resume_region = 17 : i32
// A ##(n) whose count is zero is a ##0.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {{.*}}{schedule.procedural_event_wait
// CHECK: %[[POSITIVE:.+]] = arith.cmpi sgt
// CHECK-NEXT: cf.cond_br %[[POSITIVE]], ^{{.+}}, ^[[COUNTZERO:bb[0-9]+]]
// CHECK: ^[[COUNTZERO]]:
// CHECK-NEXT: %[[PASTCOUNT:.+]] = simulation.clocking_block_event.occurred posedge
// CHECK-NEXT: cf.cond_br %[[PASTCOUNT]], ^{{bb[0-9]+}}, ^[[COUNTWAIT:bb[0-9]+]]
// CHECK: ^[[COUNTWAIT]]:
// CHECK-NEXT: %[[NOW:.+]] = simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %[[NOW]] to ^{{.+}} <{resume_region = 9 : i32
// The event of a negedge clocking block is not the posedge default clocking
// block's: the ##0 after it asks the runtime whether a posedge clocking block
// event has occurred in this time step, and then whether one is pending.
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.clocking_block_event.pending negedge
// CHECK: simulation.clocking_block_event.occurred posedge
// CHECK: simulation.suspend.edge negedge %{{.+}} to ^{{.+}} <{resume_region = 9 : i32
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} <{resume_region = 9 : i32
// The edge wait of always @(cb iff en) is still the always's repeating wait.
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} <{resume_region = 17 : i32{{.*}}> {schedule.procedural_event_wait, schedule.repeating_always_wait
// 14.10: @(cb) after a wake on the clocking event itself waits for this time
// step's clocking block event, still to come in the Observed region, not for
// the next edge.
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[WOKE:bb[0-9]+]] {{.*}}{schedule.procedural_event_wait
// CHECK: ^[[WOKE]]:
// CHECK-NEXT: %[[PENDING:.+]] = simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %[[PENDING]] to ^{{.+}} <{resume_region = 9 : i32
// A condition on a clocking input reads the sample the block takes before it
// triggers its event (14.13, lrm-2023.txt:23484-23499). Check the condition
// after sampling at the end of Observed, then resume the body after Observed.
// CHECK-LABEL: simulation.func private @unit_11(
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK-NEXT: cf.cond_br %{{.+}}, ^[[SAMPLEZERO:bb[0-9]+]], ^[[SAMPLEWAIT:bb[0-9]+]]
// CHECK-NEXT: ^[[SAMPLED:bb[0-9]+]]:
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
// CHECK-NEXT: ^[[SAMPLEWAIT]]:
// CHECK-NEXT: simulation.suspend.edge posedge %{{.+}} to ^[[SAMPLECHECK:bb[0-9]+]] <{resume_region = 17 : i32
// CHECK-NEXT: ^[[SAMPLECHECK]]:
// CHECK-NEXT: simulation.assert.clocked_sample_read
// CHECK: cf.cond_br %{{.+}}, ^[[SAMPLEENABLED:bb[0-9]+]], ^[[SAMPLEWAIT]]
// CHECK-NEXT: ^[[SAMPLEENABLED]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[SAMPLED]] <{resume_region = 9 : i32
// CHECK-NEXT: ^[[SAMPLEZERO]]:
// CHECK-NEXT: simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %{{.+}} to ^[[SAMPLECHECK]] <{resume_region = 17 : i32
// A program process woken by the clocking event resumes in Reactive (24.3.1).
// That is after the Observed region for a design clock, but not for a clock
// the program drives itself, which takes the reactive region set back
// through Observed (4.5): ##0 asks the runtime.
// CHECK-LABEL: simulation.func private @unit_12(
// CHECK-SAME: home_region = 10 : i32
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {{.*}}{schedule.procedural_event_wait
// CHECK: simulation.clocking_block_event.occurred posedge
// CHECK: simulation.suspend.delay %{{.+}} <{resume_region = 9 : i32
// CHECK: simulation.clocking_block_event.pending posedge
// CHECK: simulation.suspend.edge posedge

// The zero waits of ##0 resume after the Observed region, so no Inactive
// region intervenes (4.4, 4.5): the shared calendar may still own the design.
// PLAN: talos eval runtime-calendar eligibility: {{.*}} inactive-delay=0 {{.*}} eligible=1
// No eval body runs the always (unit_7) whose ##0 resumes after the Observed
// region, so the runtime owns its posedge wait too, while the always_ff keeps
// its generated owner.
// PLAN: talos eval owner: bit=0 actor={{[0-9]+}} continuation={{[0-9]+}}
// PLAN: talos eval runtime boundary: component={{[0-9]+}} body=<runtime:unit_7:0>
// PLAN-NOT: error

module top;
  bit clk = 0, en;
  int v, a, b, c, d, e, n, q, m, f, g, h;
  initial #1 begin en = 1; n = 0; end
  default clocking cb @(posedge clk); input v; endclocking
  clocking cbn @(negedge clk); endclocking
  initial begin @(posedge clk); ##0; a = cb.v; end
  initial begin @(cb); ##0; b = cb.v; end
  initial begin @(cb iff en); c = v; end
  initial begin @(posedge clk); ##(n); e = cb.v; end
  always_ff @(posedge clk) q <= q + 1;
  always begin @(posedge clk); ##0; m = cb.v; end
  initial begin @(cbn); ##0; f = cb.v; end
  always @(cb iff en) g++;
  initial begin @(posedge clk); @(cb); h = cb.v; end
  initial begin @(cb iff cb.v); h = 1; end
  p u();
endmodule

program p;
  default clocking pcb @(posedge top.clk); input v = top.v; endclocking
  initial begin @(posedge top.clk); ##0; top.d = pcb.v; end
endprogram
