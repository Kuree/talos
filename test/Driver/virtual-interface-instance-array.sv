// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A virtual interface selects the element of an instance array and the instance
// in a generate block that the source names, for reads, writes, events, calls,
// clocking blocks and handles taken from it, where instances that share a
// declared name, or have none, were taken for the first of them (IEEE
// 1800-2023 23.6, 25.9).
interface leaf(input bit clk);
  int q;
  clocking cb @(posedge clk);
    input q;
  endclocking
  function int add(int k);
    q += k;
    return q;
  endfunction
  task show();
    $display("%m %0d", q);
  endtask
endinterface
interface sub(input bit clk);
  leaf x(clk);
  leaf l[2](clk);
  leaf m[2][3:2](clk);
  for (genvar i = 0; i < 2; i++) begin : g
    leaf x(clk);
    if (i == 1) begin : h
      leaf x(clk);
    end
  end
endinterface
class user;
  virtual sub v;
  virtual leaf held;
  function void take();
    held = v.m[1][3];
  endfunction
  task run();
    v.g[1].x.q <= v.g[1].x.q + 100;
    @(v.g[1].x.q) $display("changed %0d %0d", v.g[1].x.q, v.g[0].x.q);
  endtask
endclass
module top;
  bit clk;
  sub a(clk), b(clk);
  virtual sub vs = a;
  virtual leaf vl;
  user u = new;
  int hits;
  always @(vs.l[1].q) hits++;
  initial begin
    #1;
    a.x.q = 1; a.l[0].q = 2; a.l[1].q = 3; a.m[0][2].q = 4; a.m[1][3].q = 5;
    a.g[0].x.q = 6; a.g[1].x.q = 7; a.g[1].h.x.q = 8;
    b.x.q = 11; b.l[0].q = 12; b.l[1].q = 13; b.m[0][2].q = 14;
    b.m[1][3].q = 15; b.g[0].x.q = 16; b.g[1].x.q = 17; b.g[1].h.x.q = 18;
    #1;
    repeat (2) begin
      $display("%0d %0d %0d %0d %0d %0d %0d %0d", vs.x.q, vs.l[0].q, vs.l[1].q,
               vs.m[0][2].q, vs.m[1][3].q, vs.g[0].x.q, vs.g[1].x.q,
               vs.g[1].h.x.q);
      vs.l[1].show();
      vs.g[1].h.x.show();
      vl = vs.m[0][2];
      $display("%0d %0d", vl.add(20), vs.l[1].add(30));
      u.v = vs;
      u.take();
      u.held.show();
      u.run();
      clk = 1;
      #1 $display("%0d %0d", vs.l[1].cb.q, vs.l[0].cb.q);
      clk = 0;
      #1 vs.l[0].q = 50;
      #1 vs = b;
    end
    // CHECK: 1 2 3 4 5 6 7 8
    // CHECK-NEXT: top.a.l[1].show 3
    // CHECK-NEXT: top.a.g[1].h.x.show 8
    // CHECK-NEXT: 24 33
    // CHECK-NEXT: top.a.m[1][3].show 5
    // CHECK-NEXT: changed 107 6
    // CHECK-NEXT: 3 2
    // CHECK-NEXT: 11 12 13 14 15 16 17 18
    // CHECK-NEXT: top.b.l[1].show 13
    // CHECK-NEXT: top.b.g[1].h.x.show 18
    // CHECK-NEXT: 34 43
    // CHECK-NEXT: top.b.m[1][3].show 15
    // CHECK-NEXT: changed 117 16
    // CHECK-NEXT: 13 12
    // The writes of 3 and 33 in a, and 43 in b, which the handle then selects.
    // CHECK-NEXT: 3
    $display("%0d", hits);
    $finish(0);
  end
endmodule
