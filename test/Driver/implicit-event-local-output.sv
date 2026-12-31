// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 6.21, 9.4.2.2. The output uses a path into a queue local to this
// activation. Only its index exists when the process waits.
module top;
  int k;
  function automatic void put(output int x);
    x = 9;
  endfunction
  always @* begin
    automatic int a[2][$];
    a[k] = {1};
    put(a[k][0]);
    $display("at %0d value %0d", $time, a[k][0]);
  end
  initial begin
    #1 k = 1;
    #1 k = 0;
    #1 $finish;
  end
endmodule
// CHECK: at 1 value 9
// CHECK-NEXT: at 2 value 9
