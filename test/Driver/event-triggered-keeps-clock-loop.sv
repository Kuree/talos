// RUN: talos -O3 --explain-scheduler %s -o %t.exe 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=DIAG < %t.diag
// RUN: talos -O3 -DIDLE --explain-scheduler %s -o %t.idle 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAN
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.idle > %t.idle.out 2> %t.idle.diag
// RUN: FileCheck %s --check-prefix=IDLE < %t.idle.out
// RUN: FileCheck %s --check-prefix=IDLE-DIAG < %t.idle.diag

// IEEE 1800-2023 10.3, 15.5.3: continuous/port watches of e.triggered keep an
// unrelated clock in the exclusive compiled clock loop; only the trigger time
// step and the next time step hand off to the runtime.

// PLAN-NOT: no fast clock loop
// PLAN-NOT: inexact-static-fanout

module sink(input bit p, output wire v);
  assign v = p;
endmodule

module top;
  event e;
  bit clk;
  wire y;
  int q, r, f, t0, t1;

  always #4 clk = ~clk;
  always @(posedge clk) q <= q + 1;
  sink u(e.triggered, y);
  always @(posedge y) begin r++; t0 = $time; end
  always @(negedge y) if ($time) begin f++; t1 = $time; end

  initial begin
`ifdef IDLE
    #801 $display("idle q=%0d r=%0d f=%0d y=%b", q, r, f, y);
`else
    #403 ->e;
    #400 ->>e;
    #200 $display("rare q=%0d r=%0d f=%0d t0=%0d t1=%0d y=%b",
                  q, r, f, t0, t1, y);
`endif
    $finish(0);
  end
endmodule

// CHECK: rare q=125 r=2 f=2 t0=803 t1=804 y=0
// DIAG: talos-signal-diagnostics {{.*}}aot_fallbacks=0 {{.*}}periodic_preparations=3 periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}
// IDLE: idle q=100 r=0 f=0 y=0
// IDLE-DIAG: talos-signal-diagnostics {{.*}}aot_fallbacks=0 {{.*}}periodic_preparations=1 periodic_clocks_high_water=1 periodic_slot_drains=0{{$}}
