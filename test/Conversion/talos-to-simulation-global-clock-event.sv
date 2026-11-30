// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 14.14, 16.5.2: $global_clock names the event expression of
// the effective global clocking declaration, a clocking event like any other.
// A procedure that waits on it resumes as one waiting on that expression
// does, in its own region, while @(sys) waits for the clocking block event
// and resumes after the Observed region (14.10). A wait with no resume region
// starts its attribute list with the schedule markers.
// CHECK-LABEL: simulation.func private @unit_4(
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} <{resume_region = 9 : i32
// CHECK-LABEL: simulation.func private @unit_5(
// CHECK: simulation.suspend.edge_iff posedge %{{.+}} iff %{{.+}} to ^{{.+}} {schedule.procedural_event_wait
// A declared iff or an event list is watched by the block's monitor process,
// which triggers its event in the Active region of the clock change; the
// waiter resumes there too.
// CHECK-LABEL: simulation.func private @unit_7(
// CHECK: simulation.suspend.event %{{.+}} to ^{{.+}} {schedule.repeating_always_wait
// CHECK-LABEL: simulation.func private @unit_9(
// CHECK: simulation.suspend.event %{{.+}} to ^{{.+}} {schedule.repeating_always_wait
// A program waiter resumes in its Reactive home (24.3.1).
// CHECK-LABEL: simulation.func private @unit_10(
// CHECK-SAME: home_region = 10 : i32
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {schedule.procedural_event_wait
// The first always is an ordinary clocked always, fused into a clocked kernel.
// CHECK-LABEL: simulation.func private @__talos_clocked_
// CHECK: simulation.suspend.edge posedge %{{.+}} to ^{{.+}} {schedule.procedural_event_wait

module top;
  logic clk = 0, en = 1, clk2 = 0;
  int a, b, c, f;
  global clocking sys @(posedge clk); endclocking
  always @($global_clock) a <= a + 1;
  always @(sys) b <= b + 1;
  always @($global_clock iff en) c <= c + 1;
  gated g(clk, en);
  listed l(clk, clk2);
  p u();
endmodule

module gated(input logic clk, en);
  int d;
  global clocking @(posedge clk iff en); endclocking
  always @($global_clock) d <= d + 1;
endmodule

module listed(input logic clk, clk2);
  int e;
  global clocking @(clk or clk2); endclocking
  always @($global_clock) e <= e + 1;
endmodule

program p;
  initial forever @($global_clock) top.f = top.f + 1;
endprogram
