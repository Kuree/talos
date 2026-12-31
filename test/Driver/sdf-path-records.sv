// RUN: %split-file %s %t
// RUN: cd %t && talos design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -DLATE design.sv -o sim && ./sim 2>&1 | FileCheck %s --check-prefix=LATE
// RUN: cd %t && not talos -DEMPTY design.sv -o sim 2>&1 | FileCheck %s --check-prefix=EMPTY

// CHECK: 26 escaped
// CHECK-NEXT: 27 hierarchical
// CHECK-NEXT: 28 primitive
// CHECK-NEXT: 29 condition
// LATE: 26 escaped
// LATE-DAG: 27 condition
// LATE-DAG: 27 hierarchical
// LATE: 28 primitive
// EMPTY: error: an SDF min:typ:max triple needs at least one value

//--- design.sv
`timescale 1ns/1ns
module leaf(input wire a, output wire y);
  assign y = a;
  specify (a => y) = 2; endspecify
endmodule
module gate_(input wire a, output wire out);
  buf #2 b(out, a);
endmodule
module conditional(input wire a, output wire y);
  specparam MODE = 0;
  wire [3:0] g = 1;
  assign y = a;
  specify
    if (g == MODE) (a => y) = 2;
    ifnone (a => y) = 7;
  endspecify
endmodule
module top;
  bit a;
  wire x, y, z, q;
  leaf \u(x) (a, x), u(a, y);
  gate_ b(a, z);
  conditional v(a, q);
  initial begin
`ifdef EMPTY
    $sdf_annotate("empty.sdf");
`else
`ifdef LATE
    #4;
`else
    $sdf_annotate("label.sdf");
`endif
    $sdf_annotate("paths.sdf");
`endif
  end
  initial #20 a = 1;
  always @(posedge x) $display("%0d escaped", $time);
  always @(posedge y) $display("%0d hierarchical", $time);
  always @(posedge z) $display("%0d primitive", $time);
  always @(posedge q) $display("%0d condition", $time);
endmodule

//--- paths.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u\(x\))
    (DELAY (ABSOLUTE (IOPATH a y (RETAIN (1)) (1 :/*typ*/ 6 : 8)))))
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE (DEVICE u/y (7)))))
  (CELL (CELLTYPE "gate_") (INSTANCE b)
    (DELAY (ABSOLUTE (DEVICE out (8))))))

//--- label.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "conditional") (INSTANCE v)
    (LABEL (ABSOLUTE (MODE 1)))
    (DELAY (ABSOLUTE (COND g==1 (IOPATH a y (9)))))))

//--- empty.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "leaf") (INSTANCE u)
    (DELAY (ABSOLUTE (IOPATH a y (::))))))
