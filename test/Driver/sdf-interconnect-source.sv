// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o start 2>&1 | FileCheck %s --check-prefix=WARN
// RUN: cd %t && ./start | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE design.sv -o late 2>&1 && ./late > late.out 2>&1
// RUN: cd %t && FileCheck %s --check-prefix=WARN < late.out
// RUN: cd %t && FileCheck %s < late.out

// An INTERCONNECT whose source is missing or not on the net of the load gives a
// warning and delays the load anyway (32.4.4), at the start and later.
// WARN-DAG: delays.sdf:4:{{[0-9]+}}: warning: SDF INTERCONNECT names no output port 's/none'
// WARN-DAG: delays.sdf:5:{{[0-9]+}}: warning: the source of this SDF INTERCONNECT is not on the net of its load
// CHECK: 25 one=1
// CHECK-NEXT: 26 two=1
// CHECK-NEXT: 27 three=1

//--- design.sv
`timescale 1ns/1ns
module source(input wire i, output wire o); assign o = i; endmodule
module load(input wire i, output wire o); assign o = i; endmodule
module top;
  logic a = 0;
  wire n, m, one, two, three;
  source s(a, n), t(a, m);
  load l1(n, one), l2(n, two), l3(n, three);
  always @(posedge one) $display("%0d one=%b", $time, one);
  always @(posedge two) $display("%0d two=%b", $time, two);
  always @(posedge three) $display("%0d three=%b", $time, three);
  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate("delays.sdf");
  end
  initial #20 a = 1;
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE)
    (DELAY (ABSOLUTE
      (INTERCONNECT s/none l1/i (5))
      (INTERCONNECT t/o l2/i (6))
      (INTERCONNECT s/o l3/i (7))))))
