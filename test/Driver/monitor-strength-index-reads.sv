// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A display caused by another argument keeps both the selector and
// the queue that the selector read (IEEE 1800-2023 21.2.3).
module top;
  int q[$] = '{0};
  bit other;
  wire [1:0] w = 2'b10;
  function automatic int pick(int v);
    $display("pick %0d", v);
    return v;
  endfunction
  initial begin
    $monitor("%0d %b %v", $time, other, w[pick(q[0])]);
    #1 other = 1;
    #1 q[0] = 1;
    #1 other = 0;
    #1 q[0] = 0;
    #1 $finish(0);
  end
endmodule

// CHECK: pick 0
// CHECK-NEXT: 0 0 St0
// CHECK-NEXT: 1 1 St0
// CHECK-NEXT: pick 1
// CHECK-NEXT: 2 1 St1
// CHECK-NEXT: 3 0 St1
// CHECK-NEXT: pick 0
// CHECK-NEXT: 4 0 St0
