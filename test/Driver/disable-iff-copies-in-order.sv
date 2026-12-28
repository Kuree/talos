// RUN: %talos -O3 --vpi=off --mlir-timing %s -o %t 2>&1 | FileCheck %s --check-prefix=PLAN
// RUN: %t | FileCheck %s
// RUN: %talos -O0 %s -o %t.O0
// RUN: %t.O0 | FileCheck %s
// RUN: %talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// One activation writes both copies of `w`. Whichever comes first, they differ
// at its update event, so the disable condition is true for a moment and every
// attempt is disabled (IEEE 1800-2023 4.6, 9.4.2, 16.12), although the
// condition is evaluated on the state itself and not on an image of it.
// PLAN: talos eval assertion inputs: roots=4 forwarded=1
// CHECK: copies=0 nets=0 enabled=8
module top;
  bit clk, s, low;
  int copies, nets, enabled;
  wire w = s;
  logic x0, x1;
  assign x0 = w;
  assign x1 = w;
  wire n0, n1;
  buf (n0, s);
  buf (n1, s);
  always #5 clk = !clk;
  always @(negedge clk) s <= !s;
  assert property (@(posedge clk) disable iff (x0 !== x1) 1 |=> low)
    else copies++;
  assert property (@(posedge clk) disable iff (n0 !== n1) 1 |=> low)
    else nets++;
  assert property (@(posedge clk) 1 |=> low) else enabled++;
  initial #92 begin
    $display("copies=%0d nets=%0d enabled=%0d", copies, nets, enabled);
    $finish(0);
  end
endmodule
