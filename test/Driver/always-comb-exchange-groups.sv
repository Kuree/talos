// RUN: talos -O0 %s -o %t.o0 && %t.o0 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --converge-limit=12000 | FileCheck %s

// always_comb blocks that write a default and then the final value can wake
// each other although their values settle. They must settle in a legal order
// (IEEE 1800-2023 4.7, 9.2.2.2.1, 9.4.2).
module top;
  bit en;
  bit [3:0] a;
  bit [7:0] b;

  // One block wakes two others, so two wake-ups go around.
  logic x0;
  logic [1:0] x1;
  logic [3:0] x2;
  logic [31:0] s0, s1, s2;
  always_comb begin
    s2 = x0;
    x2 = b;
    if (a > 3 || x1 != 0) x2 = '1;
  end
  always_comb begin
    s0 = x2;
    x0 = b;
    if (a[0]) x0 = 1;
  end
  always_comb begin
    x1 = 0;
    if (a[0]) x1 = '1;
    s1 = x0;
  end

  // Both values of the single bit are computed.
  logic [32:0] y0;
  logic y1;
  logic [31:0] u0, u1;
  always_comb begin
    y0 = b;
    if (a[0]) y0 = '1;
    u0 = y1;
  end
  always_comb begin
    y1 = b;
    if (en) y1 = 1'(a + 5);
    u1 = 32'(y0);
  end

  int bad;
  task check;
    automatic logic w0 = a[0] | b[0];
    automatic logic [3:0] w2 = a > 3 || a[0] ? '1 : b[3:0];
    automatic logic [32:0] v0 = a[0] ? '1 : 33'(b);
    automatic logic v1 = en ? ~a[0] : b[0];
    if (x0 !== w0 || x1 !== {2{a[0]}} || x2 !== w2) bad++;
    if (s0 !== 32'(w2) || s1 !== 32'(w0) || s2 !== 32'(w0)) bad++;
    if (y0 !== v0 || y1 !== v1 || u0 !== 32'(v1) || u1 !== v0[31:0]) bad++;
  endtask

  bit clk;
  always #5 clk = !clk;
  initial begin
    #1 check;
    for (int i = 0; i < 64; i++) begin
      @(posedge clk) {en, a, b} <= 13'(i * 1237 + 77);
      #2 check;
      en = !en;
      #1 check;
    end
    $display("done, %0d wrong", bad);
    // CHECK: done, 0 wrong
    $finish(0);
  end
endmodule
