// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A synchronous drive of a member of a clocking output that is a net of a
// structure or union type drives those bits of the net only, through the
// clocking block and through a virtual interface (IEEE 1800-2023 14.16,
// 14.16.2, 25.9).
typedef struct packed {
  logic [3:0] lo;
  struct packed { logic [1:0] x; logic y; } in;
  logic b;
} pt;
typedef struct { logic a; logic [2:0] b; } us;
typedef union packed {
  logic [3:0] w;
  struct packed { logic [1:0] h; logic [1:0] l; } p;
} up;
interface bif(input logic clk);
  wire pt ps;
  wire pt [1:0] pa;
  wire us n;
  wire up u;
  clocking cb @(posedge clk);
    output ps, pa, n, u;
  endclocking
endinterface
class agent;
  virtual bif v;
  task go(logic [1:0] k);
    v.cb.pa[1].in.x <= k;
  endtask
endclass
module top;
  bit clk;
  wire pt own, late;
  bif i0(clk), i1(clk);
  virtual bif v = i0;
  agent g = new;
  clocking cb @(posedge clk);
    output own;
    output #2 late;
  endclocking
  always #5 clk = !clk;
  task show();
    $display("%b %b %b %b", i0.ps, i0.pa, i1.ps, i1.pa);
    $display("%b%b %b %b %b", i0.n.a, i0.n.b, i0.u, own, late);
  endtask
  initial begin
    g.v = i1;
    #1;
    v.cb.ps.in.y <= 1;
    v.cb.ps.lo[2:1] <= 2'b10;
    v.cb.pa[0].b <= 0;
    v.cb.n.b[1] <= 1;
    i0.cb.n.a <= 0;
    v.cb.u.p.h <= 2;
    cb.own.lo <= 9;
    cb.late.in <= 5;
    g.go(2);
    #7;
    // CHECK: z10zzz1z zzzzzzzzzzzzzzz0 zzzzzzzz zzzz10zzzzzzzzzz
    // CHECK-NEXT: 0z1z 10zz 1001zzzz zzzz101z
    show();
    v = i1;
    v.cb.ps.b <= 1;
    v.cb.ps.in.x[0] <= 0;
    i0.cb.ps.b <= 0;
    cb.own.in.x[1] <= 1;
    g.v = i0;
    g.go(1);
    #10;
    // CHECK-NEXT: z10zzz10 zzzz01zzzzzzzzz0 zzzzz0z1 zzzz10zzzzzzzzzz
    // CHECK-NEXT: 0z1z 10zz 10011zzz zzzz101z
    show();
    v.cb.ps <= 8'hzz;
    i0.cb.ps.lo <= 4'hz;
    #10;
    // CHECK-NEXT: zzzzzz10 zzzz01zzzzzzzzz0 zzzzzzzz zzzz10zzzzzzzzzz
    // CHECK-NEXT: 0z1z 10zz 10011zzz zzzz101z
    show();
    $finish(0);
  end
endmodule
