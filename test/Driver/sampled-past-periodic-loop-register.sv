// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O0 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s
// RUN: talos --std=1800-2023 -O3 -emit-schedule %s -o - | FileCheck %s --check-prefix=SCHED
// RUN: talos --std=1800-2023 -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR

// Clocked samplers driven by a proven periodic clock lower to plain Active
// shift registers in the periodic loop instead of Postponed sampler ops and
// condition observers, and constant-initialized automatic indices narrow array
// samples to the single indexed element.
module top;
  typedef struct { int a; int b; } pair_t;
  bit clk;
  int n;
  bit en;
  int m[256];
  pair_t s;
  real r;
  int sig_g1, sig_g3, sig_h1, sig_h2, sig_h3, sig_h4;
  int k;
  int comb_k;

  always #1 clk = !clk;

  always_comb comb_k = $past(k, 1, , @(posedge clk));

  always_ff @(posedge clk) begin
    automatic int idx = 3;
    en <= !en;
    m[1] <= n;
    m[idx] <= n + 10;
    s.a <= n;
    s.b <= n + 1;
    r <= n * 0.5;
    sig_g1 <= $past(n, 1, n[0]);
    sig_g3 <= $past(n, 1, en == 1);
    sig_h1 <= $past(m[1]);
    sig_h2 <= $past(s.a);
    sig_h3 <= int'($past(r) * 2.0);
    sig_h4 <= $past(m[idx]);
    n <= n + 1;
  end

  always @(posedge clk) begin
    if (n == 8) begin
      $display("g1=%0d g3=%0d h1=%0d h2=%0d h3=%0d h4=%0d k=%0d",
               sig_g1, sig_g3, sig_h1, sig_h2, sig_h3, sig_h4, comb_k);
      $finish(0);
    end
  end
endmodule

// CHECK: g1=5 g3=5 h1=5 h2=5 h3=5 h4=15 k=0

// SCHED-NOT: action = suspend_observe
// SCHED: #schedule.region<kind = postponed, groups = []>

// IR-NOT: simulation.assert.clocked_sample_update
// IR-NOT: simulation.assert.clocked_sample_read
// IR-NOT: simulation.suspend.observe
// IR-NOT: !simulation.unpacked_array<256 x
// IR: simulation.nba.enqueue
