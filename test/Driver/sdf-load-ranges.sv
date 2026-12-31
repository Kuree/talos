// RUN: %split-file %s %t
// RUN: cd %t && talos design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -DLATE design.sv -o sim && ./sim | FileCheck %s

// CHECK: 22 101 100 101 000 000
// CHECK-NEXT: 26 111 111 111 111 011
// CHECK-NEXT: 28 111 111 111 111 111

//--- design.sv
`timescale 1ns/1ns
module from_(input wire [2:0] a, output wire [2:0] y);
  assign y = a;
endmodule
module load(input wire [2:0] a, output wire [2:0] y);
  assign y = a;
endmodule
module top;
  bit [2:0] b;
  wire [2:0] w, x, y, z, u, v;
  wire [2:0] n = b;
  from_ s(b, w);
  tranif1 (w[1], n[1], 1'b0);
  load one(b, x), two(b, y), three(w, z), four(n, u), five(n, v);
  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate("loads.sdf");
  end
  task show;
    $display("%0d %b %b %b %b %b", $time, x, y, z, u, v);
  endtask
  initial begin
    #20 b = 7;
    #2 show();
    #4 show();
    #2 show();
  end
endmodule

//--- loads.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY
      (ABSOLUTE (PORT one/a[1] (5)) (NETDELAY two/a[1:0] (5))
        (INTERCONNECT s/y[1] three/a[1] (5)) (NETDELAY n (5)))
      (INCREMENT (PORT five/a[2] (2))))))
