// RUN: talos --vpi=full --native-scheduler=eval -O3 %s -o %t
// RUN: %t 2>&1 | FileCheck %s
// RUN: talos --vpi=full --native-scheduler=eval -O0 %s -o %t.o0
// RUN: %t.o0 2>&1 | FileCheck %s

// IEEE 1800-2023 4.7, 9.4.2: with --vpi=full a checkpoint runs the body of each
// block, which stops at an Active handoff between the two blocks. The runtime
// runs the rest of that time step. A wake that arrives at a block at its
// handoff is no activation, also if it is queued twice.
// CHECK-NOT: status
// CHECK: 11101 0
// CHECK-NEXT: 00110 1
// CHECK-NOT: status
module top;
  bit t, x0, y0, x1, y1, p0;
  always_comb begin
    x1 = 0;
    if (~t) x1 = 1;
    if (~x0 & p0) y1 = 1;
  end
  always_comb begin
    x0 = 0;
    if (~t) x0 = 1;
    if (x1) y0 = ~t;
  end
  assign p0 = ~y0 ^ ~y1;
  initial begin
    #1 $display("%b%b%b%b%b %b", x0, x1, y0, y1, p0, t);
    t = 1;
    #1 $display("%b%b%b%b%b %b", x0, x1, y0, y1, p0, t);
  end
endmodule
