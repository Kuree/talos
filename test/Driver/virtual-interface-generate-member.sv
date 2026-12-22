// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// A virtual interface selects the variable, net, function, task or clocking
// block of the generate block that the source names, where a member of the
// interface or of another block with the same name was taken (IEEE 1800-2023
// 23.6, 25.9, 27.4).
interface ifc #(bit P = 0) (input bit clk);
  int y = 1;
  wire [7:0] w = y;
  logic [3:0] n = 1;
  logic [7:0] all = 50;
  clocking cb @(posedge clk);
    input n;
  endclocking
  function int f();
    return y;
  endfunction
  for (genvar i = 0; i < 2; i++) begin : g
    int y = 10 + i;
    wire [7:0] w = y;
    logic [3:0] n = 2 + i;
    logic [3:0] o;
    // The clock and the signal all belong to the interface, n and o to the block.
    clocking cb @(posedge clk);
      input n;
      input m = all;
      output o;
    endclocking
    function int f();
      return y;
    endfunction
    task t(int k);
      y = k;
      @(cb) $display("%m %0d %0t", y, $time);
    endtask
    if (i == 1) begin : h
      int y = 20;
      clocking cb @(negedge clk);
        input y;
      endclocking
    end
  end
  // Two blocks may share a name when only one of them is instantiated (27.5).
  if (P) begin : s
    int y = 60;
    function int f();
      return y + 1;
    endfunction
  end else begin : s
    int y = 70;
    function int f();
      return y + 2;
    endfunction
  end
endinterface
module top;
  bit clk;
  ifc a(clk), b(clk);
  virtual ifc v = a;
  ifc #(1) c(clk);
  virtual ifc #(1) u = c;
  int h, h0, h1, hc;
  always #5 clk = ~clk;
  always @(v.y) h++;
  always @(v.g[0].y) h0++;
  always @(v.g[1].y) h1++;
  always @(v.g[1].h.cb.y) hc++;
  initial begin
    #1;
    b.y = 2; b.g[0].y = 30; b.g[1].y = 31; b.g[1].h.y = 32;
    b.n = 7; b.g[0].n = 8; b.g[1].n = 9;
    #1;
    repeat (2) begin
      $display("%0d %0d %0d %0d", v.y, v.g[0].y, v.g[1].y, v.g[1].h.y);
      $display("%0d %0d %0d", v.w, v.g[0].w, v.g[1].w);
      $display("%0d %0d %0d", v.f(), v.g[0].f(), v.g[1].f());
      @(v.g[1].cb);
      $display("%0d %0d %0d %0d", v.cb.n, v.g[0].cb.n, v.g[1].cb.n,
               v.g[1].cb.m);
      v.g[1].cb.o <= 6;
      v.g[0].cb.o <= 3;
      v.g[1].t(40);
      $display("%0d %0d %0d", v.y, v.g[0].y, v.g[1].y);
      v.g[0].y = 5;
      v.g[1].h.y++;
      #1 $display("%0d %0d %0d %0d", a.g[0].o, a.g[1].o, b.g[0].o, b.g[1].o);
      @(v.g[1].h.cb) $display("%0d", v.g[1].h.cb.y);
      v = b;
      #1;
    end
    // CHECK: 1 10 11 20
    // CHECK-NEXT: 1 10 11
    // CHECK-NEXT: 1 10 11
    // CHECK-NEXT: 1 2 3 50
    // CHECK-NEXT: top.a.g[1].t 40 15
    // CHECK-NEXT: 1 10 40
    // CHECK-NEXT: 3 6 x x
    // CHECK-NEXT: 21
    // CHECK-NEXT: 2 30 31 32
    // CHECK-NEXT: 2 30 31
    // CHECK-NEXT: 2 30 31
    // CHECK-NEXT: 7 8 9 50
    // CHECK-NEXT: top.b.g[1].t 40 35
    // CHECK-NEXT: 2 30 40
    // CHECK-NEXT: 3 6 3 6
    // CHECK-NEXT: 33
    // h: the new handle. h0: 5, the new handle, 5. h1: 40, the new handle, 40.
    // hc: the samples 20 and 21, the new handle with the sample 32, then 33.
    // CHECK-NEXT: 1 3 3 4
    $display("%0d %0d %0d %0d", h, h0, h1, hc);
    v.s.y++;
    // CHECK-NEXT: 71 73 60 61 70
    $display("%0d %0d %0d %0d %0d", v.s.y, v.s.f(), u.s.y, u.s.f(), a.s.y);
    $finish(0);
  end
endmodule
