// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 10.3, 16.5.1, 16.9.3: continuous assignments and combinational
// blocks reading $past/$rose update when the sampled clock history advances.
module top;
  bit r, clk;
  wire yd, ye, ro, yd2;
  logic yc, ys;
  default clocking @(posedge clk); endclocking

  initial begin
    #24; #0 $display("24: %b %b %b %b %b rose %b", yd, ye, yc, ys, yd2, ro);
    #2; #0 $display("26: %b %b %b %b %b", yd, ye, yc, ys, yd2);
    #10; #0 $display("36: %b %b %b %b %b", yd, ye, yc, ys, yd2);
    $finish(0);
  end

  assign yd = $past(r);
  assign ye = $past(r, 1, , @(posedge clk));
  assign ro = $rose(r, @(posedge clk));
  assign yd2 = yd;
  always_comb yc = $past(r);
  always @* ys = $past(r);

  always #5 clk = !clk;
  initial begin #12 r = 1; #10 r = 0; end
endmodule

// CHECK: 24: 1 1 1 1 1 rose 0
// CHECK-NEXT: 26: 0 0 0 0 0
// CHECK-NEXT: 36: 0 0 0 0 0
