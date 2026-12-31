// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o start && ./start 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE design.sv -o late && ./late 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE --execution-tier=bytecode design.sv -o bc && ./bc 2>&1 | FileCheck %s

// A COND matches the same conditions at the start and later: signed and x
// digits, a named scope, one-bit selects of a vector, and an operator without
// spaces (32.4.1, 32.9).
// CHECK-NOT: warning:
// CHECK: 23 y=1
// CHECK-NEXT: 24 z=1
// CHECK-NEXT: 25 bit=1

//--- design.sv
`timescale 1ns/1ns
module cell_(input wire a, input wire [1:0] g, output wire y, z, output wire [1:0] w);
  assign y = a, z = a, w = {2{a}};
  specify
    if (g == 2'sb01) (a => y) = 8;
    if ((g == 2'b0x) || g[0]) (a => z) = 8;
    if (g[0] && !g[1]) (a => w[1]) = 8;
  endspecify
endmodule
module top;
  logic a = 0;
  wire y, z;
  wire [1:0] w;
  cell_ u(a, 2'b01, y, z, w);
  always @(y) if ($time >= 20) $display("%0d y=%b", $time, y);
  always @(z) if ($time >= 20) $display("%0d z=%b", $time, z);
  always @(w[1]) if ($time >= 20) $display("%0d bit=%b", $time, w[1]);
  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate("delays.sdf");
  end
  initial #20 a = 1;
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "cell_") (INSTANCE u) (DELAY (ABSOLUTE
    (COND g==2'sb01 (IOPATH a y (3)))
    (COND (g==2'b0x)||g[0] (IOPATH a z (4)))
    (COND g[0]&&!g[1] (IOPATH a w[1] (5)))))))
