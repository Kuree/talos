// RUN: talos -O0 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 7.3, Table 7-1: an unpacked union starts as the default of
// its first member, and an entry that does not exist reads as that default:
// a new event (6.17), or a struct with its members' declared initial values
// (7.2.2). An entry that a write creates gets a new event too (7.8.7).

typedef union { event e; int i; } U2;
typedef struct { U2 u; event f; } SU2;
typedef struct { int a = 5; logic [3:0] b = 4'b10x1; } SD;
typedef union { SD s; longint l; } UD;
class K; U2 p; UD d; endclass
class Base; function new(); endfunction endclass
class Derived extends Base;
  U2 u;
  function new();
    super.new();
    $display("constructor %0d", u.e == null);
  endfunction
endclass

module top;
  event g;
  U2 su; UD sd;
  U2 aa[int]; U2 q[$]; U2 dyn[]; UD ad[int];
  int hits;

  task automatic run();
    SU2 x; U2 y, z; UD w;
    $display("auto %0d %0d %0d %0d %0d", x.u.e == null, y.e == null,
             y.e == z.e, y.e == g, x.u.e == y.e);
    $display("auto member %0d %b", w.s.a, w.s.b);
    fork begin @(y.e) hits++; end join_none
    #1 -> y.e;
    #1 $display("hits %0d", hits);
  endtask

  function automatic U2 f(); endfunction

  initial begin
    static K k = new;
    Derived d;
    run();
    d = new;
    $display("derived %0d", d.u.e == k.p.e);
    $display("static %0d %0d %0d %b", su.e == null, su.e == g, sd.s.a, sd.s.b);
    $display("class %0d %0d %b", k.p.e == null, k.d.s.a, k.d.s.b);
    $display("return %0d %0d", f().e == null, f().e == f().e);
    $display("missing %0d %0d %0d %b", aa[3].e == null, q[2].e == null,
             ad[1].s.a, ad[1].s.b);
    aa[3].i = 0; q[0].i = 0; dyn = new[2];
    $display("created %0d %0d %0d %0d", aa[3].e == null, q[0].e == null,
             dyn[0].e == null, dyn[0].e == dyn[1].e);
  end
endmodule

// CHECK: auto 0 0 0 0 0
// CHECK-NEXT: auto member 5 10x1
// CHECK-NEXT: hits 1
// CHECK-NEXT: constructor 0
// CHECK-NEXT: derived 0
// CHECK-NEXT: static 0 0 5 10x1
// CHECK-NEXT: class 0 5 10x1
// CHECK-NEXT: return 0 0
// CHECK-NEXT: missing 1 1 5 10x1
// CHECK-NEXT: created 0 0 0 0
