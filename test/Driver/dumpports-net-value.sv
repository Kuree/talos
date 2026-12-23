// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 --execution-tier=native design.sv -o %t/native
// RUN: cd %t && %t/native
// RUN: FileCheck %s < %t/ports.evcd
// RUN: cd %t && talos -O1 --execution-tier=bytecode design.sv -o %t/bytecode
// RUN: cd %t && %t/bytecode
// RUN: FileCheck %s < %t/ports.evcd

// IEEE 1800-2023 21.7.4.3: the value of an inout port is the one of its net,
// also where the drivers on both sides agree on another one because of the
// delay of the net (y). A stronger net behind a switch drives from the side of
// the switch, so the sides of z differ while it is on (21.7.4.3.2).

//--- design.sv
`timescale 1ns / 1ns
module dut(inout wire y, z, input logic v);
  assign y = v;
  assign (pull0, pull1) z = 1'b1;
endmodule
module top;
  logic v = 0, on = 0;
  wire #3 y;
  wire z, low;
  assign y = v;
  assign (pull0, pull1) z = 1'b1;
  assign low = 1'b0;
  tranif1 (z, low, on);
  dut u(y, z, v);
  initial begin
    $dumpports(u, "ports.evcd");
    #5 v = 1;
    #5 on = 1;
    #5 on = 0;
    #5 $finish;
  end
endmodule

// CHECK: #3
// CHECK-NEXT: p0 6 0 <0
// CHECK-NEXT: #5
// CHECK-NEXT: pU 0 6 <2
// CHECK-NEXT: #8
// CHECK-NEXT: p1 0 6 <0
// CHECK-NEXT: #10
// CHECK-NEXT: pA 6 5 <1
// CHECK-NEXT: #15
// CHECK-NEXT: p1 0 5 <1
