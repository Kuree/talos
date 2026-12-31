// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk
// RUN: %t.chk | FileCheck %s

// A unidirectional MOS switch (with or without delay, resistive or not) passes
// the stored charge of a trireg at its input as a drive to its output, where it
// competes by strength against any driver on the output (IEEE 1800-2023 6.6.4,
// 28.7, 28.12.1, 28.13, 28.14, 28.15.2).
// CHECK: 10 free 1 111 St1 St1 St1 Pu1 weak 1 111 St1 St1 St1 Pu1 plain 1 111 St1 St1 Pu1
// CHECK-NEXT: 30 free 1 111 La1 La1 La1 Me1 weak 1 110 La1 La1 La1 We0 plain 1 110 La1 La1 We0
// CHECK-NEXT: 40 late 1 La1
// CHECK-NEXT: 50 free 1 111 St1 St1 St1 Pu1 weak 1 111 St1 St1 St1 Pu1 plain 1 111 St1 St1 Pu1

`timescale 1ns/1ns
module m_path (input wire e, inout wire y, z, r);
  trireg (large) s;
  assign s = e ? 1'b1 : 1'bz;
  nmos (y, s, 1'b1);
  nmos #1 (z, s, 1'b1);
  rnmos (r, s, 1'b1);
  specify
    (e *> y, z, r) = 5;
  endspecify
endmodule

module m_plain (input wire e, g, inout wire y, z, r, output wire late);
  trireg (large) s;
  assign s = e ? 1'b1 : 1'bz;
  nmos (y, s, 1'b1);
  nmos #1 (z, s, 1'b1);
  rnmos (r, s, 1'b1);
  nmos #1 (late, s, g);
endmodule

module top;
  bit e = 1, g = 0;
  wire yf, zf, rf;
  wire yw, zw, rw;
  wire yp, zp, rp, late;
  assign (weak0, weak1) yw = 0, zw = 0, rw = 0;
  assign (weak0, weak1) yp = 0, zp = 0, rp = 0;

  m_path uf (e, yf, zf, rf);
  m_path uw (e, yw, zw, rw);
  m_plain u0 (e, g, yp, zp, rp, late);

  task show;
    $display("%0d free %b %b%b%b %v %v %v %v weak %b %b%b%b %v %v %v %v plain %b %b%b%b %v %v %v",
             $time,
             uf.s, yf, zf, rf, uf.s, yf, zf, rf,
             uw.s, yw, zw, rw, uw.s, yw, zw, rw,
             u0.s, yp, zp, rp, yp, zp, rp);
  endtask

  initial begin
    #10 show;
    #10 e = 0;
    #10 show;
    #5 g = 1;
    #5 $display("%0d late %b %v", $time, late, late);
    e = 1;
    #10 show;
    $finish(0);
  end
endmodule
