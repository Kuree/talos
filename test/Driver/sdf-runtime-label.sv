// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 design.sv -o start && ./start 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE design.sv -o late && ./late 2>&1 | FileCheck %s
// RUN: cd %t && talos -O3 -DLATE --execution-tier=bytecode design.sv -o bc && ./bc 2>&1 | FileCheck %s

// LABEL changes a specparam, and the path delays and pulse limits that the
// source computes from it, directly or through another specparam (32.4.3). A
// delay that the file gives itself stays, unless the LABEL comes after it.
// CHECK: 23 own=1
// CHECK-NEXT: 25 after=1
// CHECK-NEXT: 29 sum=1
// CHECK-NEXT: 30 pulse=x
// CHECK-NEXT: 32 real=1
// CHECK-NEXT: 34 pulse=0

//--- design.sv
`timescale 1ns/1ns
module sum_cell(input wire a, output wire y);
  assign y = a;
  specify
    specparam CAP = 2;
    specparam DELAY = 2 * CAP + 1;
    (a => y) = DELAY;
  endspecify
endmodule
module real_cell(input wire a, output wire y);
  assign y = a;
  specify
    specparam K = 1.5;
    (a => y) = (K * 4.8, 1);
  endspecify
endmodule
module pulse_cell(input wire a, output wire y);
  assign y = a;
  specify
    specparam LIMIT = 10;
    specparam PATHPULSE$a$y = (1, LIMIT);
    (a => y) = 10;
  endspecify
endmodule
module cap_cell(input wire a, output wire y);
  assign y = a;
  specify
    specparam CAP = 2;
    (a => y) = CAP;
  endspecify
endmodule
module top;
  logic a = 0, p = 0;
  wire s, r, x, o, f;
  sum_cell u0(a, s);
  real_cell u1(a, r);
  pulse_cell u2(p, x);
  cap_cell u3(a, o), u4(a, f);
  always @(s) if ($time >= 20) $display("%0d sum=%b", $time, s);
  always @(r) if ($time >= 20) $display("%0d real=%b", $time, r);
  always @(x) if ($time >= 20) $display("%0d pulse=%b", $time, x);
  always @(o) if ($time >= 20) $display("%0d own=%b", $time, o);
  always @(f) if ($time >= 20) $display("%0d after=%b", $time, f);
  initial begin
`ifdef LATE
    #4;
`endif
    $sdf_annotate("delays.sdf");
  end
  initial begin
    #20 a = 1; p = 1;
    #4 p = 0;
  end
endmodule

//--- delays.sdf
(DELAYFILE (SDFVERSION "4.0") (DIVIDER /) (TIMESCALE 1ns)
  (CELL (CELLTYPE "sum_cell") (INSTANCE u0) (LABEL (ABSOLUTE (CAP (4)))))
  (CELL (CELLTYPE "real_cell") (INSTANCE u1) (LABEL (INCREMENT (K (1)))))
  (CELL (CELLTYPE "pulse_cell") (INSTANCE u2) (LABEL (ABSOLUTE (LIMIT (6)))))
  (CELL (CELLTYPE "cap_cell") (INSTANCE u3)
    (LABEL (ABSOLUTE (CAP (9)))) (DELAY (ABSOLUTE (IOPATH a y (3)))))
  (CELL (CELLTYPE "cap_cell") (INSTANCE u4)
    (DELAY (ABSOLUTE (IOPATH a y (3)))) (LABEL (ABSOLUTE (CAP (5))))))
