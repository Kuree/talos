// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s
// RUN: talos -O3 --vpi=off -DMIXED %s -o %t.mixed
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.mixed 2>&1 | FileCheck %s --check-prefix=MIXED
// RUN: talos -O3 --vpi=off -DLATER %s -o %t.later
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.later 2>&1 | FileCheck %s --check-prefix=LATER
// RUN: talos -O3 --vpi=off -DSTAMP %s -o %t.stamp
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.stamp 2>&1 | FileCheck %s --check-prefix=STAMP

// Resolution includes both sides of a collapsed port (IEEE 1800-2023
// 6.6.1, 23.3.3.7). A second contribution from the flop can change the
// resolved value to X on the first rise after release.
module link(input wire a, output wire b);
  wire mid = a;
  assign b = mid;
endmodule

module top;
  bit clk, r;
  int q, delay = 40;
  wire a;
  tri rst_n;
  link first(r, a);
  link second(a, rst_n);
`ifdef MIXED
  assign rst_n = q[0] ? 0 : 1'bz;
`else
  assign rst_n = 1'bz;
`endif
  wire changed = q[0];
  initial forever #5 clk = !clk;
`ifdef STAMP
  // Reading time samples the slot of the edge (20.3.1).
  always_ff @(posedge clk) q <= rst_n ? $time : 0;
`else
  always_ff @(posedge clk) q <= r ? q + 1 : 0;
`endif
  initial #12 r = 1;
  initial begin
    void'($value$plusargs("delay=%d", delay));
`ifdef STAMP
    wait (r);
`elsif MIXED
    wait (second.b);
    @(second.b);
`else
    wait (rst_n);
`endif
    #delay;
`ifdef LATER
    @(changed);
`endif
    $display("at %0t q=%0d", $time, q);
    $finish;
  end
endmodule

// CHECK-DAG: at 52 q=4
// CHECK-DAG: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
// MIXED-DAG: at 55 q=4
// MIXED-DAG: periodic_slot_drains={{[1-9][0-9]*}}
// LATER-DAG: at 55 q=5
// LATER-DAG: periodic_slot_drains={{[1-9][0-9]*}}
// STAMP-DAG: at 52 q=45
// STAMP-DAG: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
