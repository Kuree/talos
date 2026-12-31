// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two
// RUN: %t.two | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Whichever driver updates first satisfies its iff (4.9.1, 9.4.2.3).
// In the swap only a rise first passes through 11 and disables the
// assertion (16.12). Both Active orders give the same checks.
// CHECK: 1 1 1
module top;
  bit clk, go, armed, a, b, rise, fall;
  bit [1:0] pair;
  wire [1:0] bus;
  int failures;
  assign bus[0] = go;
  assign bus[1] = go;
  assign pair[0] = !go;
  assign pair[1] = go;
  always #3 clk = !clk;
  always @(posedge bus[0] iff (armed && !bus[1])) a = 1;
  always @(posedge bus[1] iff (armed && !bus[0])) b = 1;
  always @(negedge pair[0] iff (armed && !pair[1])) fall = 1;
  always @(posedge pair[1] iff (armed && pair[0])) rise = 1;
  assert property (@(posedge clk) disable iff (&pair) 1 |=> 0)
    else failures++;
  initial begin
    #2 armed = 1;
    #3 go = 1;
    #6 $display("%0d %0d %0d", int'(a) + b, int'(fall) + rise,
                 failures == fall);
    $finish(0);
  end
endmodule
