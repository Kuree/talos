// RUN: talos -emit-sim %s -o - | FileCheck %s
// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2>&1 | FileCheck %s --check-prefix=PLAN

// IEEE 1800-2023 14.11: a ##0 continues once the clocking block event has
// occurred in this time step and otherwise suspends until it occurs; that
// event is triggered in the Observed region (14.10). A module process woken by
// the clocking event itself runs before that region, so its ##0 suspends for
// zero time and resumes after it.
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^[[EDGE:bb[0-9]+]] {schedule.procedural_event_wait
// CHECK: ^[[EDGE]]:
// CHECK-NEXT: %[[ZERO:.+]] = simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %[[ZERO]] to ^{{.+}} {resume_region = 9 : i32
// After @(cb), the clocking block event has occurred: ##0 does not suspend.
// CHECK-LABEL: simulation.func private @unit_3(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {resume_region = 9 : i32
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return
// 9.4.2.3: @(cb iff en) occurs when the clocking block event does with en
// true, so it resumes after the Observed region like @(cb) and reads en
// there, waiting again while en is false.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: ^[[IFFWAIT:bb[0-9]+]]: {{.*}}2 preds
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {resume_region = 9 : i32
// CHECK: %[[EN:.+]] = simulation.ref.load %arg2 : !simulation.ref<i1> -> i1
// CHECK-NEXT: cf.cond_br %[[EN]], ^{{bb[0-9]+}}, ^[[IFFWAIT]]
// A ##(n) whose count is zero is a ##0.
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {schedule.procedural_event_wait
// CHECK: %[[POSITIVE:.+]] = arith.cmpi sgt
// CHECK-NEXT: cf.cond_br %[[POSITIVE]], ^{{.+}}, ^[[COUNTZERO:bb[0-9]+]]
// CHECK: ^[[COUNTZERO]]:
// CHECK-NEXT: %[[NOW:.+]] = simulation.time.constant 0
// CHECK-NEXT: simulation.suspend.delay %[[NOW]] to ^{{.+}} {resume_region = 9 : i32
// The event of a negedge clocking block is not the posedge default clocking
// block's: the ##0 after it waits for the next posedge one.
// CHECK-LABEL: simulation.func private @unit_8(
// CHECK: simulation.suspend.edge negedge %{{.+}} to ^{{.+}} {resume_region = 9 : i32
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {resume_region = 9 : i32
// The wait of always @(cb iff en) is still the always's repeating wait.
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {resume_region = 9 : i32, schedule.procedural_event_wait, schedule.repeating_always_wait
// A program process woken by the clocking event resumes in Reactive (24.3.1),
// after the Observed region: ##0 does not suspend.
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK-SAME: home_region = 10 : i32
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {schedule.procedural_event_wait
// CHECK-NOT: simulation.suspend
// CHECK: simulation.return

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
  int v, a, b, c, d, e, n, q, m, f, g;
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
  p u();
endmodule

program p;
  default clocking pcb @(posedge top.clk); input v = top.v; endclocking
  initial begin @(posedge top.clk); ##0; top.d = pcb.v; end
endprogram
