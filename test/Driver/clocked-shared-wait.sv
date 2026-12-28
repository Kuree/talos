// RUN: %talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: %talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: %talos -O3 --native-scheduler=generic %s -o %t.generic && %t.generic | FileCheck %s
// RUN: %talos -O3 --execution-tier=bytecode %s -o %t.bytecode && %t.bytecode | FileCheck %s

// Registers with one clock and one asynchronous reset share a wait although a
// force can write the design at any time, so that every update stays an NBA
// (IEEE 1800-2023 9.4.2.1, 10.4.2, 10.6.2). They read each other's old values, a
// forced register does not stop the others, and a reset in the time step of the
// clock edge or two edges before the updates give the same registers in every
// order of the processes (4.7).

// CHECK: reset    cnt=0 s=0 1 2 3 4 5 6 7 halves=10 turns=00 p=00 seen=x mem=0 10 20 30
// CHECK-NEXT: three    cnt=3 s=2 1 0 0 1 2 3 4 halves=12 turns=02 p=21 seen=4 mem=11 12 31 30
// CHECK-NEXT: forced   cnt=3 s=2 1 0 99 1 2 3 4 halves=12 turns=02 p=21 seen=4 mem=11 12 31 30
// CHECK-NEXT: held     cnt=4 s=3 2 1 99 99 1 2 3 halves=23 turns=83 p=22 seen=6 mem=11 12 31 32
// CHECK-NEXT: released cnt=4 s=3 2 1 99 99 1 2 3 halves=23 turns=83 p=22 seen=6 mem=11 12 31 32
// CHECK-NEXT: runs     cnt=5 s=4 3 2 1 99 99 1 2 halves=34 turns=04 p=32 seen=8 mem=11 12 31 32
// CHECK-NEXT: input    cnt=50 s=50 50 4 3 2 1 99 99 halves=22 turns=32 p=43 seen=100 mem=11 12 31 32
// CHECK-NEXT: input2   cnt=51 s=50 50 50 4 3 2 1 99 halves=22 turns=32 p=44 seen=100 mem=11 12 31 32
// CHECK-NEXT: clk1     cnt=52 s=51 50 50 50 4 3 2 1 halves=23 turns=b3 p=54 seen=100 mem=11 12 31 32
// CHECK-NEXT: clk0     cnt=52 s=51 50 50 50 4 3 2 1 halves=23 turns=b3 p=54 seen=102 mem=11 12 31 32
// CHECK-NEXT: both     cnt=0 s=0 1 2 3 4 5 6 7 halves=10 turns=b3 p=00 seen=102 mem=11 12 31 32
// CHECK-NEXT: pulses   cnt=1 s=0 0 1 2 3 4 5 6 halves=00 turns=00 p=10 seen=0 mem=13 12 31 32
// CHECK-NEXT: nba      cnt=2 s=1 0 0 1 2 3 4 5 halves=01 turns=81 p=11 seen=0 mem=13 14 31 32
// CHECK-NEXT: x        cnt=3 s=2 1 0 0 1 2 3 4 halves=12 turns=81 p=21 seen=0 mem=13 14 31 32

module flop #(parameter int W = 8, parameter logic [W-1:0] R = 0)
  (input logic clk, rst_n, input logic [W-1:0] d, output logic [W-1:0] q);
  always_ff @(posedge clk or negedge rst_n)
    if (!rst_n) q <= R; else q <= d;
endmodule
module top;
  logic clk = 0, rst_n = 1;
  logic [7:0] s [0:8];
  logic [7:0] cnt, twice, seen;
  logic [3:0] idx; logic [7:0] mem [0:3];
  struct packed { logic [3:0] hi; logic [3:0] lo; } p;
  logic [7:0] halves, turns;
  wire c = clk, r = rst_n;
  assign s[0] = cnt;
  // A chain through eight instances: each reads the register of the one before.
  for (genvar i = 0; i < 8; i++) begin : g
    flop #(8, 8'(i)) f (c, r, s[i], s[i+1]);
  end
  always @(negedge rst_n or posedge clk) if (!rst_n) cnt <= 0; else cnt <= cnt + 1;
  // Two processes write other halves of one variable.
  always_ff @(posedge clk or negedge rst_n) if (!rst_n) halves[3:0] <= 0; else halves[3:0] <= cnt[3:0];
  always_ff @(posedge clk or negedge rst_n) if (!rst_n) halves[7:4] <= 1; else halves[7:4] <= halves[3:0];
  // Two processes write one variable at different edges.
  always @(posedge clk or negedge rst_n) if (rst_n && !cnt[0]) turns <= cnt;
  always @(posedge clk or negedge rst_n) if (rst_n && cnt[0]) turns <= 8'h80 | cnt;
  // Indexed targets, also outside the range.
  always @(posedge clk or negedge rst_n) if (!rst_n) idx <= 0; else idx <= idx + 1;
  always @(posedge clk or negedge rst_n) if (rst_n) mem[idx] <= mem[idx[1:0] ^ 1] + 1;
  always @(posedge clk or negedge rst_n) if (!rst_n) p <= '0; else p.hi <= p.lo + 1;
  always @(posedge clk or negedge rst_n) if (rst_n) p.lo <= p.hi;
  // These stay processes of their own.
  always @(posedge clk or negedge rst_n) begin twice = cnt; twice += twice; end
  always @(negedge clk) seen = twice;
  task show(string what);
    $display("%-8s cnt=%0d s=%0d %0d %0d %0d %0d %0d %0d %0d halves=%h turns=%h p=%h%h seen=%0d mem=%0d %0d %0d %0d", what, cnt,
      s[1], s[2], s[3], s[4], s[5], s[6], s[7], s[8], halves, turns, p.hi, p.lo, seen, mem[0], mem[1], mem[2], mem[3]);
  endtask
  task tick; #5 clk = 1; #5 clk = 0; #1; endtask
  initial begin
    foreach (mem[i]) mem[i] = 10 * i;
    turns = 0;
    #1 rst_n = 0; #1 show("reset");
    #1 rst_n = 1;
    repeat (3) tick; show("three");
    // A forced register keeps its value; the others go on with it (10.6.2).
    force g[3].f.q = 8'd99; #1 show("forced");
    tick; show("held");
    release g[3].f.q; #1 show("released");
    tick; show("runs");
    force cnt = 8'd50; repeat (2) tick; show("input");
    release cnt; tick; show("input2");
    // A forced clock makes the edge.
    #1 force clk = 1; #1 show("clk1");
    clk = 1; #1 release clk; #1 clk = 0; #1 show("clk0");
    // Reset in the time step of the clock edge: the reset is last in every order.
    #5 rst_n = 0; clk = 1; #1 show("both");
    #1 rst_n = 1; #1 clk = 0;
    // Two edges in one time step, before the updates.
    #5 clk = 1; #0 clk = 0; #0 clk = 1; #1 show("pulses");
    clk = 0; #5;
    // The clock itself changes with an NBA.
    clk <= 1; #1 show("nba");
    // An unknown reset: 1 to x is a negedge, and the reset is not 1.
    rst_n = 1'bx; #1 show("x");
    $finish(0);
  end
endmodule
