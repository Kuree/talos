// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The dynamic index needs all 64 elements, including a[0][0].
module top;
  int a[2][32];
  bit c;
  function automatic int f(int j); return a[0][0] + a[j][0]; endfunction
  function automatic int g(int j); return a[j][0] + a[0][0]; endfunction
  always @(posedge c) for (int i = 0; i < 1; i++)
    $display("%0d %0d", $past(f(i)), $past(g(i)));
  initial begin
    a[0][0] = 3;
    #1 c = 1;
    #1 c = 0; a[0][0]++;
    #1 c = 1;
    #1 c = 0;
    #1 c = 1;
  end
endmodule

// CHECK: 0 0
// CHECK-NEXT: 6 6
// CHECK-NEXT: 8 8
