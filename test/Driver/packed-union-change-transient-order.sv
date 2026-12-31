// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s && %t.2s | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vr && %t.vr | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vf && %t.vf | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.wk && %t.wk | FileCheck %s

// Explicit @(u.b) keeps per-root NBA ordering so 0 -> X -> 0 in one slot does
// not wake it while 0 -> 1 -> 0 does; combinational ChangeToBits watchers stay
// merge-safe and still observe a 0 -> 1 -> 0 round trip at both scalar and
// wide widths (IEEE 1800-2023 4.6(b), 6.11.2, 7.3.1, 9.4.2).
// CHECK: explicit=0,1,2 comb_v=1,1 comb_w=1,1
module top;
  typedef union packed { bit [31:0] b; logic [31:0] l; } u32_t;
  typedef union packed { bit [199:0] b; logic [199:0] l; } u200_t;

  logic clk = 0;
  int step = 0;
  logic [7:0] idx = 8'd180;
  u32_t u = '0;
  u32_t v = '0;
  u200_t w = '0;
  bit armed = 0;
  int explicit_wakes = 0;
  int comb_v_runs = 0;
  int comb_w_runs = 0;
  bit v_out, w_out;

  always #5 clk = ~clk;

  always_ff @(posedge clk) begin
    if (step == 1) begin
      // 0 -> X -> 0 in the same NBA barrier: no converted change for @(u.b).
      u.l[0] <= 1'bx;
      u.l[0] <= 1'b0;
    end else if (step == 2) begin
      // 0 -> 1 -> 0 in the same NBA barrier: converted round trip on all three.
      u.l[0] <= 1'b1;
      u.l[0] <= 1'b0;
      v.l[0] <= 1'b1;
      v.l[0] <= 1'b0;
      w.l[0] <= 1'b1;
      w.l[0] <= 1'b0;
      w.l[idx +: 16] <= 16'h0;
    end else if (step == 3) begin
      u.l[0] <= 1'b1;
      v.l[0] <= 1'b1;
      w.l[0] <= 1'b1;
    end
  end

  always @(u.b)
    if (armed) explicit_wakes++;

  always_comb begin
    v_out = v.b[0];
    if (armed) comb_v_runs++;
  end

  always_comb begin
    w_out = w.b[0];
    if (armed) comb_w_runs++;
  end

  int e1, e2, e3;
  int cv_before, cv_saw_roundtrip, cw_before, cw_saw_roundtrip;
  initial begin
    @(negedge clk);
    armed = 1;
    step = 1;
    @(negedge clk);
    e1 = explicit_wakes;
    cv_before = comb_v_runs;
    cw_before = comb_w_runs;
    step = 2;
    @(negedge clk);
    e2 = explicit_wakes;
    cv_saw_roundtrip = (comb_v_runs > cv_before);
    cw_saw_roundtrip = (comb_w_runs > cw_before);
    step = 3;
    @(negedge clk);
    e3 = explicit_wakes;
    $display("explicit=%0d,%0d,%0d comb_v=%0d,%0d comb_w=%0d,%0d",
             e1, e2, e3, cv_saw_roundtrip, v_out, cw_saw_roundtrip, w_out);
    $finish(0);
  end
endmodule
