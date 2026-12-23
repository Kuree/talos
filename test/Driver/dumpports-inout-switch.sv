// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 --execution-tier=native design.sv -o %t/native
// RUN: cd %t && %t/native
// RUN: FileCheck %s < %t/ports.evcd
// RUN: cd %t && talos -O1 --execution-tier=bytecode design.sv -o %t/bytecode
// RUN: cd %t && %t/bytecode
// RUN: FileCheck %s < %t/ports.evcd

// IEEE 1800-2023 21.7.4.3.1, 21.7.4.3.2: a switch is a primitive that drives an
// inout port from its side of the port, so two sides that drive the same value
// give 0 or 1, not D, U, L or H.

//--- design.sv
`timescale 1ns / 1ns
module dut(inout wire p, q, r, input logic e, v);
  wire k;
  assign k = v;
  tranif1 t(p, k, e);
  nmos n(q, v, e);
  wire w;
  assign (weak0, weak1) w = v;
  tranif1 b(r, w, e);
endmodule
module top;
  wire p, q, r;
  logic e = 0, v = 0, te = 1, tv = 0;
  assign p = te ? tv : 1'bz;
  assign q = te ? tv : 1'bz;
  assign r = te ? tv : 1'bz;
  dut u(p, q, r, e, v);
  initial begin
    $dumpports(u, "ports.evcd");
    #10 e = 1;
    #10 v = 1;
    #10 tv = 1;
    #10 te = 0;
    #10 $finish(0);
  end
endmodule

// CHECK: #0
// CHECK-DAG: pD 6 0 <0
// CHECK-DAG: pD 6 0 <1
// CHECK-DAG: pD 6 0 <2
// CHECK: #10
// CHECK-DAG: p0 6 0 <0
// CHECK-DAG: p0 6 0 <1
// CHECK-DAG: pd 6 0 <2
// CHECK: #20
// CHECK-DAG: pA 6 6 <0
// CHECK-DAG: pA 6 6 <1
// CHECK: #30
// CHECK-DAG: p1 0 6 <0
// CHECK-DAG: p1 0 6 <1
// CHECK-DAG: pu 0 6 <2
// CHECK: #40
// CHECK-DAG: pH 0 6 <0
// CHECK-DAG: pH 0 6 <1
// CHECK-DAG: pH 0 3 <2
