// RUN: talos -O3 --vpi=full %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: talos -O3 --vpi=off %s -o %t.off
// RUN: %t.off | FileCheck %s

// The runtime takes a time step over while generated processes are ready: the
// deferred assertion needs its regions. The processes that wait for t1 and t2
// still run in that time step, before the assertion reports (IEEE 1800-2023 4.5,
// 9.4.2, 16.4). The two always_comb blocks wake each other and stop at an Active
// handoff meanwhile (4.7).

module top;
  bit s, go, x, q, u, v, seen, clk, t1, t2;
  int n;
  always_comb begin x = 0; if (s) x = 1; u = q ^ go; end
  always_comb begin q = 0; if (s) q = 1; v = x; seen = go; end
  always #2 clk = ~clk;
  always @(posedge clk) begin
    n++;
    go = ~go;
    assert #0 (n < 0) else $display("r%0d %b%b", n, seen, u);
    t1 = ~t1;
  end
  always @(t1) begin t2 = ~t2; $display("t1 %0t", $time); end
  always @(t2) $display("t2 %0t", $time);
  initial #15 $finish(0);
  // CHECK: t1 2{{$}}
  // CHECK-NEXT: t2 2{{$}}
  // CHECK-NEXT: r1
  // CHECK-NEXT: t1 6{{$}}
  // CHECK-NEXT: t2 6{{$}}
  // CHECK-NEXT: r2
  // CHECK-NEXT: t1 10{{$}}
  // CHECK-NEXT: t2 10{{$}}
  // CHECK-NEXT: r3
  // CHECK-NEXT: t1 14{{$}}
  // CHECK-NEXT: t2 14{{$}}
  // CHECK-NEXT: r4
endmodule
