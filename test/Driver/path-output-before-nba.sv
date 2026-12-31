// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 30.4.3, 4.4.2. The output rises at time 5. Even
// after #0 its reader precedes the update from the rising clock.
// CHECK: seen=0 final=7
module sample(input wire t, d, output logic q);
  always @(posedge t) q = d;
  specify (posedge t => (q +: d)) = 1; endspecify
endmodule

module top;
  bit clk, t;
  int r, seen = -100;
  wire q;
  sample u(t, 1'b1, q);
  always #5 clk = !clk;
  always @(posedge clk) r <= 7;
  initial #4 t = 1;
  initial @(posedge q) #0 seen = r;
  initial #8 begin
    $display("seen=%0d final=%0d", seen, r);
    $finish(0);
  end
endmodule
