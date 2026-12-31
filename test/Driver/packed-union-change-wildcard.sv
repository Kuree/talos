// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.rt && %t.rt | FileCheck %s

// The bit member has four changes and the raw one eight (6.11.2, 7.3.1). @*
// waits for all of u and n, so it runs at each of the eight, and six of them
// leave bit 65 of the bit member at zero (9.4.2.2).
// CHECK: 4 6 6 8
module top;
  typedef union packed { bit [70:0] b; logic [70:0] l; } U;
  U u;
  wire U n = u;
  bit armed, p, q;
  int changes, via_net, direct, raw;
  always @(u.b) if (armed) changes++;
  always @(u.l) if (armed) raw++;
  always @* begin
    p = 0;
    if (u.b[66:63] == 0) p = 1;
  end
  always @* begin
    q = 0;
    if (!n.b[65]) q = 1;
  end
  always @(posedge p) if (armed) direct++;
  always @(posedge q) if (armed) via_net++;
  initial begin
    #1 u.l = 0;
    #1 armed = 1;
    #1 u.l[65] = 1'bx;
    #1 u.l[65] = 1'bz;
    #1 u.l[65] = 1;
    #1 u.l[65] <= 1'bz;
    #1 u.l[65] <= 1'bx;
    #1 u.l[65] <= 0;
    #1 u.l[65] <= 1;
    #1 u.l[65] <= 0;
    #1 $display("%0d %0d %0d %0d", changes, direct, via_net, raw);
    $finish(0);
  end
endmodule
