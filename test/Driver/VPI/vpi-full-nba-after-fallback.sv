// RUN: talos --vpi=full -O0 %s -o %t.x
// RUN: %t.x | FileCheck %s
// RUN: talos --vpi=full -O3 %s -o %t.x
// RUN: %t.x | FileCheck %s

// The two always_comb blocks hand off to each other, which the runtime does
// with writable VPI: the design leaves the generated schedule at time 1. The
// nonblocking assignment after that, from code that stages into a slot of the
// schedule, still takes place, with its X and Z bits (IEEE 1800-2023 4.6(b),
// 6.3.1, 10.4.2). The simulation ended with an error.
module top;
  bit s, x, q, v;
  logic go = 0, u, seen;
  logic [0:3] values = 4'b0x1z;
  always_comb begin
    x = 0;
    if (s) x = 1;
    u = q ^ go;
  end
  always_comb begin
    q = 0;
    if (s) q = 1;
    v = x;
    seen = go;
  end
  initial begin
    #1 go = 1;
    // CHECK: u=0 seen=0
    // CHECK-NEXT: u=x seen=x
    // CHECK-NEXT: u=1 seen=1
    // CHECK-NEXT: u=x seen=z
    for (int i = 0; i < 4; i++) begin
      #1 go <= values[i];
      #1 $display("u=%b seen=%b", u, seen);
    end
    $finish(0);
  end
endmodule
