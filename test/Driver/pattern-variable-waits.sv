// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Variables of a pattern belong to the pattern. A block, a function or an
// assignment with such variables waits for the value that is matched
// (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2, 10.3.2, 10.6.1, 12.6).
class C;
  int v;
  function new(int x);
    v = x;
  endfunction
endclass

typedef union tagged {
  void Empty;
  int I;
  C H;
  struct { bit [3:0] a; bit [7:0] b; } S;
} U;

typedef struct packed {
  logic [3:0] op;
  logic [7:0] x;
} P;

module top;
  U u;
  P p;
  int y, z, k, m, pa;
  logic [7:0] w, l;
  logic [15:0] e;
  wire logic [31:0] c;
  C h1, h2;

  function automatic int f(input U x);
    case (x) matches
      tagged I .n: return n;
      tagged S '{.a, .b}: return a + b;
      tagged H .h: return h.v;
      default: return 0;
    endcase
  endfunction
  function int g();
    if (u matches tagged S '{.a, .b}) return b;
    return 1;
  endfunction

  always_comb y = f(u);
  always_comb begin
    z = 0;
    if (u matches tagged S '{.a, .b} &&& a > 2) z = b;
  end
  always_comb
    case (u) matches
      tagged I .n: w = n[7:0];
      default: w = '0;
    endcase
  always @*
    case (p) matches
      '{4'h1, .v}: e = v;
      '{.o, 8'h7}: e = o + 100;
      default: e = 1;
    endcase
  always_latch if (p matches '{4'h2, .v}) l = v;
  // @* does not wait for what only the function reads (9.2.2.2.2).
  always @* k = g();
  always_comb m = u matches tagged S '{.a, .b} ? a * b : 5;
  assign c = f(u);
  initial assign pa = f(u);

  task show;
    #1 $display("%0t: y %0d z %0d w %0d e %0d l %0d k %0d m %0d c %0d pa %0d",
                $time, y, z, w, e, l, k, m, c, pa);
  endtask
  initial begin
    h1 = new(40);
    h2 = new(50);
    show;
    u = tagged I 7;
    p = '{1, 5};
    show;
    u = tagged S '{3, 9};
    p = '{3, 7};
    show;
    u = tagged S '{1, 9};
    p = '{2, 8};
    show;
    p.x = 77;
    u = tagged H h1;
    show;
    u = tagged H h2;
    show;
    u = tagged I 9;
    show;
    u = tagged Empty;
    show;
    $finish(0);
  end
endmodule

// CHECK: 1: y 0 z 0 w 0 e x l x k 0 m 5 c 0 pa 0
// CHECK: 2: y 7 z 0 w 7 e 5 l x k 0 m 5 c 7 pa 7
// CHECK: 3: y 12 z 9 w 0 e 103 l x k 0 m 27 c 12 pa 12
// CHECK: 4: y 10 z 0 w 0 e 1 l 8 k 0 m 9 c 10 pa 10
// CHECK: 5: y 40 z 0 w 0 e 1 l 77 k 0 m 5 c 40 pa 40
// CHECK: 6: y 50 z 0 w 0 e 1 l 77 k 0 m 5 c 50 pa 50
// CHECK: 7: y 9 z 0 w 9 e 1 l 77 k 0 m 5 c 9 pa 9
// CHECK: 8: y 0 z 0 w 0 e 1 l 77 k 0 m 5 c 0 pa 0
