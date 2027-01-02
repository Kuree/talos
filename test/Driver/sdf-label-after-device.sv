// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos -O3 --execution-tier=bytecode design.sv -o sim && ./sim | FileCheck %s
// RUN: cd %t && talos --vpi=full -emit-talos design.sv -o - | FileCheck %s --check-prefix=IR

// The constructs of an SDF file apply in their order. A LABEL evaluates each
// primitive delay that names the specparam again, so it replaces the value of
// an earlier DEVICE. A DEVICE without a value changes nothing (IEEE 1800-2023
// 28.16, 32.3, 32.4.3, 32.5).

// one:   buf #cap, no value, then cap = 6
// CHECK-DAG: {{^}}one 26 1
// CHECK-DAG: {{^}}one 46 0
// set:   buf #cap, 8, then cap = 6
// CHECK-DAG: {{^}}set 26 1
// CHECK-DAG: {{^}}set 46 0
// more:  buf #cap, 2 + 3, then cap = 2 + 2
// CHECK-DAG: {{^}}more 24 1
// CHECK-DAG: {{^}}more 44 0
// last:  buf #cap, cap = 6, then 6 + 3
// CHECK-DAG: {{^}}last 29 1
// CHECK-DAG: {{^}}last 49 0
// rise:  bufif1 #(cap, 3), 8 and 9, then cap = 6: a change to z takes the lower
// CHECK-DAG: {{^}}rise 26 1
// CHECK-DAG: {{^}}rise 49 0
// CHECK-DAG: {{^}}rise 66 z
// off:   bufif1 #(3, 3, cap), 8, 9 and 10, then cap = 6
// CHECK-DAG: {{^}}off 28 1
// CHECK-DAG: {{^}}off 49 0
// CHECK-DAG: {{^}}off 66 z
// twice: buf #(2 * cap), 8, then cap = 6
// CHECK-DAG: {{^}}twice 32 1
// CHECK-DAG: {{^}}twice 52 0
// other: buf #3, 8, then cap = 6
// CHECK-DAG: {{^}}other 28 1
// CHECK-DAG: {{^}}other 48 0

// Each corner of min:typ:max has its own value.
// IR: vpi_primitive_delay_banks_fs = array<i64: 1, 5000000, 6000000, 7000000>
// IR: vpi_primitive_delay_banks_fs = array<i64: 1, 5000000, 5000000, 6000000, 6000000, 7000000, 7000000>

//--- design.sv
`timescale 1ns/1ns
module one(input wire a, e, output wire y); specparam cap = 1:2:3; buf #cap (y, a); endmodule
module set(input wire a, e, output wire y); specparam cap = 2; buf #cap (y, a); endmodule
module more(input wire a, e, output wire y); specparam cap = 2; buf #cap (y, a); endmodule
module last(input wire a, e, output wire y); specparam cap = 2; buf #cap (y, a); endmodule
module rise(input wire a, e, output wire y); specparam cap = 2; bufif1 #(cap, 3) (y, a, e); endmodule
module off(input wire a, e, output wire y); specparam cap = 2; bufif1 #(3, 3, cap) (y, a, e); endmodule
module twice(input wire a, e, output wire y); specparam cap = 2, both = 2 * cap; buf #both (y, a); endmodule
module other(input wire a, e, output wire y); specparam cap = 2; buf #3 (y, a); endmodule
module top;
  bit a, e = 1;
  wire [0:7] y;
  one u0(a, e, y[0]);
  set u1(a, e, y[1]);
  more u2(a, e, y[2]);
  last u3(a, e, y[3]);
  rise u4(a, e, y[4]);
  off u5(a, e, y[5]);
  twice u6(a, e, y[6]);
  other u7(a, e, y[7]);
  string names[8] = '{"one", "set", "more", "last", "rise", "off", "twice", "other"};
  initial $sdf_annotate("delays.sdf");
  initial begin
    #20 a = 1;
    #20 a = 0;
    #20 e = 0;
  end
  for (genvar g = 0; g < 8; g++)
    always @(y[g]) if ($time >= 20) $display("%s %0d %b", names[g], $time, y[g]);
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "one") (INSTANCE *)
    (DELAY (ABSOLUTE (DEVICE y ()))) (LABEL (ABSOLUTE (cap 5:6:7))))
  (CELL (CELLTYPE "set") (INSTANCE *)
    (DELAY (ABSOLUTE (DEVICE y (8)))) (LABEL (ABSOLUTE (cap 5:6:7))))
  (CELL (CELLTYPE "more") (INSTANCE *)
    (DELAY (INCREMENT (DEVICE y (3)))) (LABEL (INCREMENT (cap 2))))
  (CELL (CELLTYPE "last") (INSTANCE *)
    (LABEL (ABSOLUTE (cap 6))) (DELAY (INCREMENT (DEVICE y (3)))))
  (CELL (CELLTYPE "rise") (INSTANCE *)
    (DELAY (ABSOLUTE (DEVICE y (8) (9)))) (LABEL (ABSOLUTE (cap 6))))
  (CELL (CELLTYPE "off") (INSTANCE *)
    (DELAY (ABSOLUTE (DEVICE y (8) (9) (10)))) (LABEL (ABSOLUTE (cap 6))))
  (CELL (CELLTYPE "twice") (INSTANCE *)
    (DELAY (ABSOLUTE (DEVICE y (8)))) (LABEL (ABSOLUTE (cap 6))))
  (CELL (CELLTYPE "other") (INSTANCE *)
    (DELAY (ABSOLUTE (DEVICE y (8)))) (LABEL (ABSOLUTE (cap 6)))))
