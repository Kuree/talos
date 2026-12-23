// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 --execution-tier=native design.sv -o %t/native
// RUN: cd %t && %t/native
// RUN: FileCheck %s < %t/ports.evcd
// RUN: cd %t && talos -O1 --execution-tier=bytecode design.sv -o %t/bytecode
// RUN: cd %t && %t/bytecode
// RUN: FileCheck %s < %t/ports.evcd

// IEEE 1800-2023 21.7.4.3.1: an inout port that only the test fixture drives
// is D, U or N and one that only the instance drives is L, H or X. 0 and 1
// are for both sides, A, B and the like for two that differ. The direction
// can change without the value (time 15 to 25).

//--- design.sv
`timescale 1ns / 1ns
module dut(inout wire z, input logic e, v);
  assign z = e ? v : 1'bz;
endmodule
module top;
  logic te = 1, tv = 0, e = 0, v = 1;
  wire z;
  assign (pull0, pull1) z = te ? tv : 1'bz;
  dut u(z, e, v);
  initial begin
    $dumpports(u, "ports.evcd");
    #5 tv = 1;
    #5 te = 0; e = 1;
    #5 te = 1;
    #5 e = 0;
    #5 te = 0;
    #5 te = 1; e = 1; v = 0;
    #5 te = 0;
    #5 v = 1'bx;
    #5 e = 0; te = 1; tv = 1'bx;
    #5 $finish;
  end
endmodule

// CHECK: #0
// CHECK: pD 5 0 <0
// CHECK: #5
// CHECK: pU 0 5 <0
// CHECK: #10
// CHECK: pH 0 6 <0
// CHECK: #15
// CHECK: p1 0 6 <0
// CHECK: #20
// CHECK: pU 0 5 <0
// CHECK: #25
// CHECK: pF 0 0 <0
// CHECK: #30
// CHECK: pB 6 5 <0
// CHECK: #35
// CHECK: pL 6 0 <0
// CHECK: #40
// CHECK: pX 6 6 <0
// CHECK: #45
// CHECK: pN 5 5 <0
