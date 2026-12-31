// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk
// RUN: %t.chk | FileCheck %s

// A unidirectional MOS switch passes the resolved value of its input net
// (IEEE 1800-2023 28.7, 28.12.4, 28.13). The losing drive on a wand or wor
// behind an nmos must not survive to be re-resolved by a different wired rule
// on the output, with or without module paths.
// CHECK: 10 path 00 00 plain 00 00 tran=11 631 631
// CHECK-NEXT: 30 path 11 11 plain 11 11 tran=11 631 631
// CHECK-NEXT: 50 path 00 00 plain 00 00 tran=11 631 631

`timescale 1ns/1ns
module leaf_path (input wire a, output wor y, output wand z);
  wand w;
  wor q;
  assign w = 1'b1;
  assign w = a;
  assign q = 1'b0;
  assign q = a;
  nmos (y, w, 1'b1);
  nmos (z, q, 1'b1);
  specify
    (a *> y, z) = 4;
  endspecify
endmodule

module leaf_plain (input wire a, output wor y, output wand z);
  wand w;
  wor q;
  assign w = 1'b1;
  assign w = a;
  assign q = 1'b0;
  assign q = a;
  nmos (y, w, 1'b1);
  nmos (z, q, 1'b1);
endmodule

module top;
  logic a = 0;
  wor yp, y0, wy;
  wand zp, z0, wx;
  logic en = 1'bx;
  tran (wx, wy);
  pullup (weak1) (wy);
  assign (weak0, strong1) wy = en ? 1'b1 : 1'bz;
  leaf_path up (a, yp, zp);
  leaf_plain u0 (a, y0, z0);

  task show;
    $display("%0d path %b%b %b%b plain %b%b %b%b tran=%b%b %v %v", $time,
             up.w, up.q, yp, zp, u0.w, u0.q, y0, z0, wx, wy, wx, wy);
  endtask

  initial begin
    #10 show;
    #10 a = 1;
    #10 show;
    #10 a = 0;
    #10 show;
    $finish(0);
  end
endmodule
