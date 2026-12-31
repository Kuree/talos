// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi
// RUN: %t.vpi | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// Procedural and constraint accesses to fields of an interface-local class
// object through a virtual interface dispatch to the selected interface
// instance's elaborated class layout (IEEE 1800-2023 25.9).
interface pif;
  class Inner;
    int x = 5;
  endclass
  class Base;
    int base_v = 11;
    static int s = 100;
  endclass
  class I extends Base;
    bit [15:0] b = 3;
    Inner j = new;
  endclass
  I obj = new;
  I arr[2];
endinterface

module top;
  pif a(), c();
  virtual pif w;
  int calls = 0;

  function int pick();
    calls++;
    return 0;
  endfunction

  task automatic inc_ref(ref bit [15:0] v);
    v = v + 16'd7;
  endtask

  class Cons;
    virtual pif v;
    rand int x;
    constraint c1 { x == v.obj.b; }
  endclass
  Cons cons = new;
  virtual pif ws[1];

  initial begin
    a.arr[0] = new; a.arr[0].b = 41;
    c.arr[0] = new; c.arr[0].b = 51;
    a.obj.b = 10; c.obj.b = 20;
    a.obj.j.x = 61; c.obj.j.x = 62;
    a.obj.s = 101; c.obj.s = 202;

    w = a;
    $display("a %0d %0d %0d %0d %0d", w.obj.b, w.obj.base_v, w.obj.j.x,
             w.obj.s, w.arr[0].b);
    // CHECK: a 10 11 61 101 41

    w = c;
    w.obj.b += 5;
    w.obj.b[3:0] = 4'hA;
    w.obj.j.x = 63;
    w.obj.s = 303;
    inc_ref(w.obj.b);
    $display("c %0h %0d %0d %0d %0d", c.obj.b, c.obj.j.x, c.obj.s, a.obj.s,
             w.arr[0].b);
    // CHECK-NEXT: c 21 63 303 101 51

    ws[0] = a;
    ws[pick()].obj.b++;
    cons.v = a;
    $display("once %0d %0d %0d %0d", calls, a.obj.b, cons.randomize(), cons.x);
    // CHECK-NEXT: once 1 11 1 11

    w = a;
    w.obj.b <= 16'h1234;
    #1;
    w.obj.b[7:0] <= 8'hAB;
    #1;
    $display("nba %0h null=%0d", a.obj.b, w.obj == null);
    // CHECK-NEXT: nba 12ab null=0
    w.obj = null;
    $display("cleared %0d", a.obj == null && w.obj == null);
    // CHECK-NEXT: cleared 1
  end
endmodule
