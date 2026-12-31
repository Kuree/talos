// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Read-modify-write through a part-select of a static class property accessed
// via a virtual interface keeps a direct storage reference instead of building
// an argument reference (IEEE 1800-2023 8.9, 11.4.1, 11.4.2, 25.9).
class Base;
  int x;
  static int n;
endclass

interface Bus;
  class Cell extends Base;
    static int local_s;
  endclass
  Cell o = new;
endinterface

module top;
  Bus a(), b();
  virtual Bus v;

  // IR-NOT: !simulation.argument_ref
  // IR: simulation.ref.extract
  initial begin
    Base::n = 32'h0000_01ff;
    a.o.local_s = 32'h0000_000a;
    b.o.local_s = 32'h0000_0020;
    a.o.x = 32'h0000_0005;
    b.o.x = 32'h0000_0010;

    v = a;
    v.o.n[7:0]++;
    v.o.n[15:8] += 8'd2;
    v.o.local_s[7:0]++;
    v.o.x[7:0]++;

    v = b;
    v.o.n[7:0]++;
    v.o.local_s[7:0] += 8'd3;
    v.o.x[7:0] += 8'd4;

    $display("res %08x %0d %0d %0d %0d", Base::n, a.o.local_s, b.o.local_s,
             a.o.x, b.o.x);
    // CHECK: res 00000301 11 35 6 20
  end
endmodule
