// RUN: talos -O0 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s
// RUN: talos -O0 --debug-check-wakeups %s -o %t.checked
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.checked 2>&1 | FileCheck %s
// RUN: talos -O0 -DWATCH %s -o %t.watch
// RUN: %t.watch | FileCheck %s --check-prefix=WATCH

// The fork's NBAs share a dirty word with the clocked registers. The
// shorter process ends with an assignment pending. Both variables of the
// fork retain their updates and every edge still has a batch (4.6(b)).
// CHECK-DAG: end 40 20 41 40 40 40
// The runtime counts 17 batched registers per edge and 60 task commits.
// Direct replay of the 120 ordered records adds no runtime commits.
// CHECK-DAG: aot_nba_commits=740 aot_nba_batches=40

// The fork issues a's NBA before waking the counter. At a's first rise
// the iff sees count still odd. The resumed process sees both updates
// (IEEE 1800-2023 4.6(b), 10.4.2).
// WATCH: edge 1 2
// WATCH: end 40 20 41 40 40 40
module top;
  bit clk, pulse;
  int a, b, count = 1;
  int r[16];
  // The ordered queue publishes both changes of q[0] on every clock.
  logic [127:0] q = 0;
  int rises;
  always @(posedge q[0]) ++rises;
  always @(posedge clk) begin
    q[7:0] <= 1;
    q[7:0] <= 0;
    q[127:64] <= q[127:64] + 1;
  end
  always #5 clk = ~clk;
  initial fork
    forever @(posedge clk) begin
      a <= a + 1;
      pulse = ~pulse;
    end
    repeat (20) begin
      @(posedge clk);
      b <= 0;
      b[7:0] <= b + 1;
    end
  join_none
  for (genvar i = 0; i < 16; ++i) begin : lane
    always @(posedge clk) r[i] <= r[i] + (i + 1);
  end
  always @(pulse)
    count <= count + 1;
`ifdef WATCH
  initial begin
    @(posedge a[0] iff (count[0]));
    $display("edge %0d %0d", a, count);
  end
`endif
  initial #400 begin
    $display("end %0d %0d %0d %0d %0d %0d", a, b, count, r[0], rises, q[127:64]);
    $finish(0);
  end
endmodule
