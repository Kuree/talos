// REQUIRES: native-elf
// RUN: %target_clang -fPIC -shared -nostdlib %S/Inputs/vpi-put-pre-active-clock.c -I%resource_dir/include -o %t.so
// RUN: talos -O1 --vpi=full --native-scheduler=eval %s %t.so -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2> %t.diag | FileCheck %s
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag

// A cocotb-style clock (Inputs/vpi-put-pre-active-clock.c): a cbAfterDelay
// callback toggles vclk every 5 ns with a zero-delay vpiInertialDelay put
// (IEEE 1800-2023 38.34, lrm-2023.txt:73558-73559). The callback runs in
// Pre-Active (Table 4-1, lrm-2023.txt:4026; 4.4.3.2, lrm-2023.txt:3624), and
// the put lands at the slot's Pre-NBA point, "before the events in the NBA
// region are evaluated" (4.4.3.3, lrm-2023.txt:3629). The same callback first
// writes pulse at once (vpiNoDelay), so on each rising edge of vclk the NBA
// update of r is pending when the put lands: always_ff @(posedge vclk)
// samples the old r, and so does the task the waiter calls on the edge. s
// follows q and is watched by a cbValueChange callback. No design clock
// runs, so the runtime scheduler runs every slot, as with cocotb driving a
// core's clock. The bytecode twin is vpi-put-pre-active-clock-bytecode.test.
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

// The puts take no observation lease: each lands through the external write
// a vpiNoDelay put takes. A lease per put would make the runtime subscribe
// every wait that static fanout serves for the put's slot (high water 6,
// not 3).
// DIAG: subscriptions_high_water=3 subscribers_examined=

module top;
  timeunit 1ns; timeprecision 1ns;
  bit pulse, vclk;
  logic [7:0] r = 0, q = 0, s;
  always_ff @(posedge pulse) r <= r + 8'd1;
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
