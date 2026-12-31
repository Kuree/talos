// RUN: talos -O1 %s -o %t.o1
// RUN: %t.o1 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.chk
// RUN: %t.chk | FileCheck %s

// Equal subgraphs are merged while routes are collected, so a long shared
// prefix (both directed nmos and bidirectional tran) behind many parallel
// cells stays well under the merged route limit (IEEE 1800-2023 28.7, 28.8,
// 30.6).
// CHECK: hold 20 1 We1
// CHECK: mos 25 1
// CHECK: tran 25 1
// CHECK: mos 45 0
// CHECK: tran 45 0
// CHECK: done 00

`timescale 1ns/1ns
module stage_mos (input wire i, output wire o);
  nmos (o, i, 1'b1);
  specify (i => o) = 2; endspecify
endmodule

module last_mos (input wire i, output wire o);
  nmos (o, i, 1'b1);
  specify (i => o) = 3; endspecify
endmodule

module stage_tran (inout wire i, inout wire o);
  tran (o, i);
  specify
    (i => o) = 2;
    (o => i) = 2;
  endspecify
endmodule

module hold_leaf (input wire c0, inout wire p0, inout wire p1);
  wire t0;
  pullup (weak1) (p1);
  tran (p0, t0);
  nmos (t0, p1, c0);
  specify
    (c0, p1 *> p0) = 5;
    (c0, p0 *> p1) = 1;
  endspecify
endmodule

module top #(int N = 120, int M = 60, int K = 72);
  bit a;
  logic hv0 = 1'b1, hv2 = 1'bx;
  wire hw0;
  wire #4 hw2;
  assign (strong0, weak1) hw0 = hv0 ? hv2 : 1'bz;
  assign (strong0, strong1) hw2 = hv2;
  hold_leaf uh (hv2, hw2, hw0);
  wire [N:0] wm;
  assign wm[0] = a;
  for (genvar j = 0; j < N; j++) begin : taps_m
    nmos (wm[j + 1], wm[j], 1'b1);
  end
  wire bm, ym;
  for (genvar j = 0; j < K; j++) begin : bank_m
    stage_mos s (wm[N], bm);
  end
  last_mos zm (bm, ym);

  wire [M:0] wt;
  assign wt[0] = a;
  for (genvar j = 0; j < M; j++) begin : taps_t
    tran (wt[j + 1], wt[j]);
  end
  wire bt, yt;
  for (genvar j = 0; j < K; j++) begin : bank_t
    stage_tran s (wt[M], bt);
  end
  last_mos zt (bt, yt);

  always @(ym) if ($time > 10) $display("mos %0d %b", $time, ym);
  always @(yt) if ($time > 10) $display("tran %0d %b", $time, yt);

  initial begin
    #20 a = 1; hv0 = 1'b0;
    #0 $display("hold %0d %b %v", $time, hw0, hw0);
    #20 a = 0;
    #20 $display("done %b%b", ym, yt);
    $finish(0);
  end
endmodule
