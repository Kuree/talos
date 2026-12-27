// RUN: talos -O3 --vpi=off %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2>&1
// RUN: FileCheck %s < %t.out
// RUN: talos -O3 --vpi=off -DLATER %s -o %t.later
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.later > %t.later.out 2>&1
// RUN: FileCheck %s --check-prefix=LATER < %t.later.out
// RUN: talos -O3 --vpi=off -DPORTS %s -o %t.ports
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.ports 2>&1 | FileCheck %s

`ifdef PORTS
// The constant port and both drivers settle at time zero. Only the
// selected driver contributes a value (IEEE 1800-2023 4.9.1, 6.6.1).
module increment(input wire en, input int q, output wire [31:0] d);
  assign d = en ? q + 1 : 'z;
  assign d = en ? 'z : 0;
endmodule
`endif

// The copy and next state settle at time zero. A falling reset at 38
// clears the three increments before the next rising edge at 45
// (IEEE 1800-2023 4.5, 4.9.1, 9.2.2.2, 9.4.2.1, 10.4.2).
module top;
  bit clk, rst_n;
  wire c = clk;
  int q, delay = 40;
  always #5 clk = !clk;
`ifdef PORTS
  wire [31:0] d;
  increment inc(1'b1, q, d);
`else
  int d;
  always_comb d = q + 1;
`endif
  always_ff @(posedge c or negedge rst_n) q <= rst_n ? d : 0;
  initial begin
    #12 rst_n = 1;
    #26 rst_n = 0;
    #4 rst_n = 1;
  end
  initial begin
    void'($value$plusargs("delay=%d", delay));
    #1 $display("startup %0b %0d", c, d);
    wait (rst_n);
    #delay;
`ifdef LATER
    // The change of d after the NBA at 55 needs a runtime wake (9.4.2).
    @(d);
`endif
    $display("at %0t q=%0d d=%0d", $time, q, d);
    $finish;
  end
endmodule

// CHECK-DAG: startup 0 1
// CHECK-DAG: at 52 q=1 d=2
// CHECK-DAG: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
// LATER-DAG: at 55 q=2 d=3
// LATER-DAG: periodic_slot_drains={{[1-9][0-9]*}}
