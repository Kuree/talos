// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// The variable second index leaves a[1] as the written prefix. A change
// of a[0][0] must still wake the block (9.2.2.2.1, 11.5.3).
module top;
  function int row(int n);
    $write("R");
    if (n) row = n;
    else row = 0;
  endfunction
  bit [1:0][1:0] a;
  int j = 1;
  always_comb a[row(1)][j] = a[0][0];
  initial begin
    #1 $display("%b", a[1]);
    a[0][0] = 1;
    #1 $display("%b", a[1]);
    // CHECK: {{^}}R00
    // CHECK-NEXT: {{^}}R10
  end
endmodule
