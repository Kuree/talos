// RUN: %split-file %s %t
// RUN: cd %t && talos -O3 --execution-tier=native design.sv -o %t/native
// RUN: cd %t && %t/native
// RUN: FileCheck %s < %t/ports.evcd
// RUN: cd %t && talos -O1 --execution-tier=bytecode design.sv -o %t/bytecode
// RUN: cd %t && %t/bytecode
// RUN: FileCheck %s < %t/ports.evcd

// IEEE 1800-2023 10.6.2: a force overrides all drivers of a net, and a release
// gives the net the value of its drivers again. While a bit of an inout port
// is forced, no side of the port decides its value, so $dumpports writes a
// state of unknown direction for it (21.7.4.3.1).

//--- design.sv
`timescale 1ns / 1ns
module dut(inout wire [3:0] z, input logic e);
  assign (pull0, pull1) z = e ? 4'b0101 : 4'bz;
endmodule
module top;
  logic e = 1;
  wire [3:0] z;
  assign z = 4'b0011;
  dut u(z, e);
  initial begin
    $dumpports(u, "ports.evcd");
    #5 force z = 4'b1111;
    #5 force z = 4'b0000;
    #5 release z;
    #5 force z[2:1] = 2'b10;
    #5 release z[2];
    #5 release z; e = 0;
    #5 force z[1:0] = 2'b01;
    #5 force z[3:2] = 2'bzx;
    #5 release z;
    #5 $finish;
  end
endmodule

// CHECK: #0
// CHECK: p0AB1 6650 0566 <0
// CHECK: #5
// CHECK-NEXT: p1111 0000 6666 <0
// CHECK-NEXT: #10
// CHECK-NEXT: p0000 6666 0000 <0
// CHECK-NEXT: #15
// CHECK-NEXT: p0AB1 6650 0566 <0
// CHECK-NEXT: #20
// CHECK-NEXT: p0101 6060 0606 <0
// CHECK-NEXT: #25
// CHECK-NEXT: p0A01 6660 0506 <0
// CHECK-NEXT: #30
// CHECK: pDDUU 6600 0066 <0
// CHECK-NEXT: #35
// CHECK-NEXT: pDD01 6660 0006 <0
// CHECK-NEXT: #40
// CHECK-NEXT: pF?01 0660 0606 <0
// CHECK-NEXT: #45
// CHECK-NEXT: pDDUU 6600 0066 <0
