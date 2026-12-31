// RUN: %split-file %s %t && talos -O0 %t/design.sv -o %t.o0 && %t.o0 +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 %t/design.sv -o %t.o3 && %t.o3 +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --two-state %t/design.sv -o %t.ts && %t.ts +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --vpi=read %t/design.sv -o %t.vr && %t.vr +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --vpi=full %t/design.sv -o %t.vf && %t.vf +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %t/design.sv -o %t.gen && %t.gen +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %t/design.sv -o %t.bc && %t.bc +sdf=%t/late.sdf | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %t/design.sv -o %t.wc && %t.wc +sdf=%t/late.sdf | FileCheck %s

// IEEE 1800-2023 32.4.1, 32.9: runtime $sdf_annotate updates procedural
// specify path delays for both function and direct writers.
// CHECK: fn=11,18 direct=11,18

//--- late.sdf
(DELAYFILE
  (SDFVERSION "3.0") (TIMESCALE 1ns)
  (CELL (CELLTYPE "dut_fn") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3)))))
  (CELL (CELLTYPE "dut_direct") (INSTANCE)
    (DELAY (ABSOLUTE (IOPATH a y (3))))))

//--- design.sv
`timescale 1ns/1ns

module dut_fn(input wire a, d, output logic y = 0);
  function automatic void put(input logic v); y = v; endfunction
  always @(posedge a) put(d);
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module dut_direct(input wire a, d, output logic y = 0);
  always @(posedge a) y = d;
  specify (posedge a => (y : d)) = 6; endspecify
endmodule

module top;
  bit a = 0, d = 1;
  wire yf, yd;
  int tf_hi = -1, tf_lo = -1, td_hi = -1, td_lo = -1;
  dut_fn uf(a, d, yf);
  dut_direct ud(a, d, yd);

  always @(posedge yf) tf_hi = $time;
  always @(negedge yf) if ($time > 0) tf_lo = $time;
  always @(posedge yd) td_hi = $time;
  always @(negedge yd) if ($time > 0) td_lo = $time;

  initial begin
    string sdf;
    if (!$value$plusargs("sdf=%s", sdf))
      $fatal(1, "missing +sdf");
    #5 a = 1;
    #7 a = 0; d = 0;
    #1 $sdf_annotate(sdf, uf);
    $sdf_annotate(sdf, ud);
    #2 a = 1;
    #10 $display("fn=%0d,%0d direct=%0d,%0d", tf_hi, tf_lo, td_hi, td_lo);
    $finish(0);
  end
endmodule
