// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A change of representation is an event (9.4.2, 20.5). A selector
// can change without changing the result of an expression.
module top;
  real a[2];
  bit i;
  int direct, selected, bits;
  always @(a[0]) direct++;
  always @(a[i]) selected++;
  always @($realtobits(a[i])) bits++;
  initial begin
    #1 a[0] = -0.0;
    #1 a[0] <= $bitstoreal(64'h7ff8000000000001);
    #1 a[1] = a[0];
    #1 i = 1;
    #1 a[0] = a[1];
    #1 $display("%0d %0d %0d", direct, selected, bits);
    // CHECK: 2 2 2
    a[1] <= $bitstoreal(64'h7ff8000000000002);
    #1 $display("%0d %0d %0d", direct, selected, bits);
    // CHECK-NEXT: 2 3 3
  end
endmodule
