// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o start && ./start 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE design.sv -o late && ./late 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE --execution-tier=bytecode design.sv -o bc && ./bc 2>&1 | FileCheck %s

// INTERCONNECT and PORT delays act at the load port, with the twelve transition
// delays and the pulse limits of the file, whether the file comes at the start
// or later (32.4.4, 32.8). Another load of the same source keeps its own delay.
// A MOS switch behind the port reads the delayed value, as an expression does.
// CHECK: 20 plain=1
// CHECK-NEXT: 25 one=1
// CHECK-NEXT: 26 var=1
// CHECK-NEXT: 27 two=1
// CHECK-NEXT: 28 pulse=x
// CHECK-NEXT: 29 mos=1
// CHECK-NEXT: 30 pulse=0
// CHECK-NEXT: 46 one=0
// CHECK-NEXT: 47 two=0
// CHECK-NEXT: 48 var=0
// CHECK-NEXT: 49 mos=0
// CHECK-NEXT: 61 twelve=x
// CHECK-NEXT: 77 twelve=z

//--- design.sv
`timescale 1ns/1ns
module source(input wire i, output wire o); assign o = i; endmodule
module load(input wire i, output wire o); assign o = i; endmodule
module var_load(input var logic i, output wire o); assign o = i; endmodule
module mos_load(input wire i, output wire o); nmos (o, i, 1'b1); endmodule
module top;
  logic a = 0, p = 0, q = 0;
  wire n, one, two, plain, v, pulse, twelve, mos;
  source s(a, n);
  load l1(n, one), l2(n, two), l3(n, plain), l4(p, pulse), l5(q, twelve);
  var_load l6(n, v);
  mos_load l7(n, mos);
  always @(one) if ($time >= 20) $display("%0d one=%b", $time, one);
  always @(two) if ($time >= 20) $display("%0d two=%b", $time, two);
  always @(plain) if ($time == 20) $display("%0d plain=%b", $time, plain);
  always @(v) if ($time >= 20) $display("%0d var=%b", $time, v);
  always @(pulse) if ($time >= 20) $display("%0d pulse=%b", $time, pulse);
  always @(twelve) if ($time >= 20) $display("%0d twelve=%b", $time, twelve);
  always @(mos) if ($time >= 20) $display("%0d mos=%b", $time, mos);
  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate("delays.sdf");
  end
  initial begin
    #20 a = 1; p = 1;
    #2 p = 0;
    #18 a = 0;
    #10 q = 'x;
    #20 q = 'z;
  end
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "top") (INSTANCE) (DELAY (ABSOLUTE
    (INTERCONNECT s/o l1/i (5) (6))
    (INTERCONNECT s/o l2/i (7))
    (INTERCONNECT s/o l7/i (9))
    (PORT l4/i ((8) (1) (5)))
    (PORT l5/i (1) (2) (3) (4) (5) (6) (11) (8) (9) (10) (7) (12))
    (PORT l6/i (6) (8))))))
