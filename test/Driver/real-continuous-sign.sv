// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

module top;
  real q, r, delayed;
  assign r = q;
  assign #1 delayed = q;
  wire [63:0] a = $realtobits(r);
  wire [63:0] b = $realtobits(delayed);
  clocking cb @(q); endclocking
  int n, clocks;
  always @(cb) clocks++;
  always @(r or delayed) n++;
  initial begin
    #3 q = -0.0;
    #3 $display("%h %h %0d %0d", a, b, n, clocks);
    q <= 0.0;
    #3 $display("%h %h %0d %0d", a, b, n, clocks);
  end
endmodule

// CHECK: 8000000000000000 8000000000000000 2 1
// CHECK-NEXT: 0000000000000000 0000000000000000 4 2
