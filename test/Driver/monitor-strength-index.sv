// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s --check-prefix=TWO

// The strength can change without the selector changing, and the selector
// can change without the strength changing (IEEE 1800-2023 21.2.1.4, 21.2.3).
// Each time step that changes one of them evaluates the list once.
module top;
  bit i, enable, other;
  wire [1:0] w;
  assign (weak1, weak0) w = 2'b11;
  assign (strong1, strong0) w[1] = enable ? 1'b1 : 1'bz;
  function automatic bit pick(bit v);
    $display("pick %b", v);
    return v;
  endfunction
  initial begin
    $monitor("%0d %b %v", $time, other, w[pick(i)]);
    #1;
    #1 i = 1;
    #1 enable = 1;
    #1 other = 1;
    #1 enable = 0;
    #1 $finish(0);
  end
endmodule

// CHECK: pick 0
// CHECK-NEXT: 0 0 We1
// CHECK-NEXT: pick 1
// CHECK-NEXT: pick 1
// CHECK-NEXT: 3 0 St1
// CHECK-NEXT: pick 1
// CHECK-NEXT: 4 1 St1
// CHECK-NEXT: pick 1
// CHECK-NEXT: 5 1 We1
// CHECK-NOT: pick

// TWO: pick 0
// TWO-NEXT: 0 0 We1
// TWO-NEXT: pick 1
// TWO-NEXT: 2 0 St0
// TWO-NEXT: pick 1
// TWO-NEXT: 3 0 St1
// TWO-NEXT: pick 1
// TWO-NEXT: 4 1 St1
// TWO-NEXT: pick 1
// TWO-NEXT: 5 1 St0
// TWO-NOT: pick
