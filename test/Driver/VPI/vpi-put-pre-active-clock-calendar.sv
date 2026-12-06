// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-pre-active-clock.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval --mlir-timing %s %t.so -o %t 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// vpi-put-pre-active-clock.sv with the design's own clock in place of pulse:
// a time callback toggles vclk every 5 ns with a zero-delay vpiInertialDelay
// put (IEEE 1800-2023 38.34, lrm-2023.txt:73558-73559), at 35 from a
// cbAtStartOfSimTime, at 50 from a cbNextSimTime, otherwise from a
// cbAfterDelay callback, all of them in Pre-Active (Table 4-1,
// lrm-2023.txt:4026-4032). Each rising edge of vclk shares its slot with a
// rising edge of clk, whose NBA update of r is pending when the put lands at
// the Pre-NBA point (4.4.3.3, lrm-2023.txt:3629): always_ff @(posedge vclk)
// and the waiter's task see the old r. The design runs on the runtime's
// calendar (PLAN), whose generated clock loop runs the time callbacks when
// it enters the slot of a clock edge and keeps the edge. The bytecode twin
// is vpi-put-pre-active-clock-calendar-bytecode.test.
// PLAN: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// CHECK: s t=0 s=100
// CHECK-NEXT: vclk t=5 r=0 q=0
// CHECK-NEXT: vclk t=15 r=1 q=0
// CHECK-NEXT: s t=15 s=101
// CHECK-NEXT: vclk t=25 r=2 q=1
// CHECK-NEXT: s t=25 s=102
// CHECK-NEXT: vclk t=35 r=3 q=2
// CHECK-NEXT: s t=35 s=103
// CHECK-NEXT: vclk t=45 r=4 q=3
// CHECK-NEXT: s t=45 s=104
// CHECK-NEXT: vclk t=55 r=5 q=4
// CHECK-NEXT: s t=55 s=105
// CHECK-NEXT: final r=6 q=5 s=105

// The puts take no observation lease. The generated clock loop is prepared
// once, then again only after the six rising edges of vclk, whose
// coordinator hands its NBA cut to the runtime so that the put lands first.
// A lease per put would also make the runtime take the slots of the other
// toggles (11 preparations).
// DIAG: periodic_preparations=7 periodic_clocks_high_water=
// DIAG-SAME: periodic_slot_drains={{[1-9][0-9]*}}{{$}}

module top;
  timeunit 1ns; timeprecision 1ns;
  bit clk, vclk;
  logic [7:0] r = 0, q = 0, s;
  always #5 clk = !clk;
  always_ff @(posedge clk) r <= r + 8'd1;
  always_ff @(posedge vclk) q <= r;
  always_comb s = q + 8'd100;
  task automatic note();
    $display("vclk t=%0t r=%0d q=%0d", $time, r, q);
  endtask
  initial forever begin
    @(posedge vclk);
    note();
  end
  initial #62 $finish;
  final $display("final r=%0d q=%0d s=%0d", r, q, s);
endmodule
