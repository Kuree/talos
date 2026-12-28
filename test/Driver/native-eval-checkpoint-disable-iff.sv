// RUN: talos -O0 %s -o %t.O0
// RUN: %t.O0 | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.2s
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.2s > %t.log 2>&1
// RUN: FileCheck %s < %t.log
// RUN: FileCheck %s --check-prefix=ROUTE < %t.log
// RUN: talos -O3 --vpi=full %s -o %t.full
// RUN: %t.full | FileCheck %s

// The rare path of a clocked block calls the runtime, so its source process
// runs that activation. The updates of q in order (IEEE 1800-2023 4.6, 10.4.2)
// then raise q for a moment at 20, which cancels the attempt that began at 15
// (16.12). The other attempts fail at 15, 35, 45 and 55. The second block does
// the same with r at 30: g fails at 15, 25, 45 and 55. Every block runs once at
// each of the five edges, and x takes the last of its updates.
module top;
  bit c, q, r;
  int k, f, g, n, x, sum, a[$];
  string s;
  always #5 c = !c;
  always @(posedge c) k <= k + 1;
  always @(negedge c) begin
    x <= 1;
    if (k == 2) begin
      a.push_back(k);
      q <= 1;
      q <= 0;
      x <= 2;
      x <= x + 3;
    end else
      q <= 0;
    sum += k;
  end
  always @(negedge c) begin
    n <= n + 1;
    if (k == 3) begin
      s = $sformatf("%0d", x);
      r <= 1;
      r <= 0;
    end
  end
  assert property (@(posedge c) disable iff (q) 1 |=> 0) else f++;
  assert property (@(posedge c) disable iff (r) 1 |=> 0) else g++;
  initial #58 begin
    $display("%0d %0d %0d %0d %0d %s", f, g, n, sum, a.size(), s);
    $finish(0);
  end
endmodule
// CHECK: {{^}}4 4 5 15 1 4{{$}}
// ROUTE: aot_fallbacks=0 aot_checkpoints={{[1-9]}}
