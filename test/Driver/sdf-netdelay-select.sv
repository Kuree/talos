// RUN: %split-file %s %t
// RUN: cd %t && talos design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -DLATE design.sv -o sim && ./sim 2>&1 | FileCheck %s --check-prefix=NONE --check-prefix=CHECK
// RUN: cd %t && not talos -DSPLIT design.sv -o sim 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: cd %t && talos -DSPLIT -DLATE design.sv -o sim && not ./sim 2>&1 | FileCheck %s --check-prefix=SPLIT

// NETDELAY with a select of a net delays the bits of each load port that are
// connected to these bits of the net, whatever ranges the two have (IEEE
// 1800-2023 23.3.3, 32.4.4). A port that is wider than a signed net repeats its
// last bit. A select that no load has changes nothing.
// NONE: nets.sdf:9:9: warning: SDF NETDELAY cannot apply port select 'n12[3]'
// CHECK: 1110 1001 1110 0011 1101 1110 1110 1110 0111 1100 0000 0001 0001 000111 000111
// CHECK-NEXT: 1111 1111 1111 1111 1111 1111 1111 1111 1111 1111 0001 0011 0011 111111 001111
// SPLIT: split.sdf:4:17: error: SDF NETDELAY cannot delay only the bits 'n3[0]' of port 'a'
// SPLIT-NOT: 1111

//--- design.sv
`timescale 1ns/1ns
module down(input wire [3:0] a, output wire [3:0] y); assign y = a; endmodule
module up(input wire [0:3] a, output wire [3:0] y); assign y = a; endmodule
module below(input wire [-1:2] a, output wire [3:0] y); assign y = a; endmodule
module two(input wire [1:0][1:0] a, output wire [3:0] y); assign y = a; endmodule
module both(input var bit [3:0] a, output wire [3:0] y); assign y = a; endmodule
module record(input struct packed { logic [1:0] h; logic [0:1] l; } a, output wire [3:0] y); assign y = a; endmodule
module one(input wire a, output wire [3:0] y); assign y = {3'b0, a}; endmodule
module narrow(input wire [1:0] a, output wire [3:0] y); assign y = {2'b0, a}; endmodule
module wide(input wire [0:5] a, output wire [5:0] y); assign y = a; endmodule
module top;
  bit [3:0] b;
  wire [3:0] n0 = b, n1 = b, n2 = b, n3 = b, n4 = b, n5 = b;
  wire [7:4] n6 = b, n7 = b;
  wire [-4:-1] n8 = b;
  wire [1:0][1:0] n9 = b;
  wire [0:0] n10 = b[0];
  wire [3:0] n11 = b, n12 = b;
  wire signed [3:0] n13 = b;
  wire [3:0] n14 = b;
  wire [3:0] y[0:12];
  wire [5:0] z[0:1];
  up u0(n0, y[0]), u1(n1, y[1]);
  below u2(n2, y[2]);
  two u3(n3, y[3]);
  both u4(n4, y[4]);
  record u5(n5, y[5]);
  down u6(n6, y[6]);
  up u7(n7, y[7]), u8(n8, y[8]), u9(n9, y[9]);
  one u10(n10, y[10]);
  narrow u11(n11, y[11]), u12(n12, y[12]);
  wide u13(n13, z[0]), u14(n14, z[1]);
  initial begin
`ifdef LATE
    #4;
`endif
`ifdef SPLIT
    $sdf_annotate("split.sdf");
`else
    $sdf_annotate("nets.sdf");
`endif
  end
  initial begin
    #20 b = 15;
    #2 foreach (y[i]) $write("%b ", y[i]);
    $display("%b %b", z[0], z[1]);
    #5 foreach (y[i]) $write("%b ", y[i]);
    $display("%b %b", z[0], z[1]);
  end
endmodule

//--- nets.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY
      (ABSOLUTE (NETDELAY n0[0] (6)) (NETDELAY n1[2:1] (6)) (NETDELAY n2[0] (6))
        (NETDELAY n3[3:2] (6)) (NETDELAY n4[1] (6)) (NETDELAY n5[0] (6))
        (NETDELAY n6[4] (6)) (NETDELAY n7[4] (6)) (NETDELAY n8[-4] (6))
        (NETDELAY n9[0] (6)) (NETDELAY n10[0] (6)) (NETDELAY n11[1] (6))
        (NETDELAY n12[2:1] (6)) (NETDELAY n13[3] (6)) (NETDELAY n14[3] (6))
        (NETDELAY n12[3] (6))))))

//--- split.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY
      (ABSOLUTE (NETDELAY n3[0] (6))))))
