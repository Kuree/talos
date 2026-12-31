// RUN: talos -O3 %s -o %t
// RUN: %t --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc --converge-limit=12000 | FileCheck %s

// One process can wait to rearm until its peer has finished both stores
// (4.7, 9.4.2). A subsequent change of the queue element must still wake
// the peer, and other listeners still see its pulses.
module top;
  typedef union packed { bit b; logic raw; } U;
  U enable;
  bit q[$] = {0};
  bit [7:0] x, y, z;
  bit on, seen;
  always_comb begin
    x = 2;
    if (enable.b | q[0]) x = 11;
    z = y;
  end
  always_comb begin
    y = 4;
    if (on && enable.b && x != 0) y = 13;
  end
  always @(posedge x[0]) seen = 1;
  initial begin
    #1 enable.raw = 0;
    #1 on = 1;
    #1 enable.raw = 1;
    #1 $display("%0d %0d %0d %b", x, y, z, seen);
    enable.raw = 0;
    #1 q[0] = 1;
    #1 $display("%0d %0d %0d", x, y, z);
    $finish(0);
  end
  // CHECK: 11 13 13 1
  // CHECK-NEXT: 11 4 4
endmodule
