// RUN: talos -O0 --two-state %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --two-state --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// With two states the only driver of a network of switches gives z, not 0, once
// it lets go. Behind a module path, a net with a delay, or a MOS switch with a
// delay the network still has its older 1, which a 0 would turn into an unknown
// value and thus 0 (IEEE 1800-2023 28.12.1, 28.16, 30.6).
// CHECK: 10 111 11
// CHECK-NEXT: 21 010 01
// CHECK-NEXT: 27 000 00

`timescale 1ns/1ns
module cell_ (inout wire a, inout wire y);
  tran (y, a);
  specify
    (a *> y) = 5;
    (y *> a) = 5;
  endspecify
endmodule
module quick (inout wire a, inout wire y);
  tran (y, a);
  specify
    (a *> y) = 0;
    (y *> a) = 0;
  endspecify
endmodule
module top;
  bit e = 1;
  wire a, b, c, d, x;
  wire #5 y;
  assign a = e ? 1'b1 : 1'bz;
  cell_ u (a, b);
  quick q (a, b);
  assign x = e ? 1'b1 : 1'bz;
  tran (x, y);
  assign c = e ? 1'b1 : 1'bz;
  nmos #5 (d, c, 1'b1);
  nmos (d, c, 1'b1);
  task show;
    $display("%0d %b%b%b %b%b", $time, a, b, c, x, y);
  endtask
  initial begin
    #10 show;
    #10 e = 0;
    #1 show;
    #6 show;
  end
endmodule
