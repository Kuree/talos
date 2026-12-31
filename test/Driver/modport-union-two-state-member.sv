// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s

// A modport port can name a 2-state member of a union with 4-state members. A
// module that has the port reads X and Z bits as zeros, writes known bits, and
// leaves the bits around a part alone (IEEE 1800-2023 6.11.2, 7.3, 25.5.4).
// CHECK: read 0010 1
// CHECK-NEXT: part xzxx0010
// CHECK-NEXT: whole 10101010
// CHECK-NEXT: bits xx0zxz1x
// CHECK-NEXT: later 1x
// CHECK-NEXT: element xx1x zz10
typedef union {logic [7:0] raw; bit [7:0] b;} U;
typedef union {logic [15:0] raw; bit [3:0] w[3:0];} V;
interface Bus;
  U u, v, w, a[2];
  V e;
  modport mp(ref .p(u.b), ref .q(v.b), ref .r(w.b), ref .s(a[1].b), ref .t(e.w));
endinterface
module Worker(Bus.mp io);
  int k = 5;
  initial begin
    #1 $display("read %b %b", io.p[3:0], io.p[1]);
    io.p[1:0] = 2;
    io.q = 8'haa;
    io.r[k] = 0;
    io.r[1 +: 1] = 1;
    io.s[1] <= 1;
    io.t[3][1] = 1;
    io.t[2][1:0] = 2;
  end
endmodule
module top;
  Bus i();
  Worker dut(i);
  initial begin
    i.u.raw = 8'bxzxx001z;
    i.v.raw = 'x;
    i.w.raw = 8'bxxzzxzzx;
    i.a[1].raw = 'x;
    i.e.raw = 16'bxzxx_zzzz_zzzz_xxxx;
    #2 $display("part %b", i.u.raw);
    $display("whole %b", i.v.raw);
    $display("bits %b", i.w.raw);
    $display("later %b", i.a[1].raw[1:0]);
    $display("element %b %b", i.e.raw[3:0], i.e.raw[11:8]);
  end
endmodule
