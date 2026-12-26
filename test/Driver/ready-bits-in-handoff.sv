// RUN: talos -O3 --vpi=full %s -o %t.full
// RUN: %t.full | FileCheck %s
// RUN: talos -O3 --vpi=off %s -o %t.off
// RUN: %t.off | FileCheck %s

// go changes twice in one time step. The two always_comb blocks wake each other,
// so one of them can stand at an Active handoff when the runtime takes the step
// over (IEEE 1800-2023 4.7). The rest of its body still runs, and both blocks see
// the last value of go (9.2.2.2, 9.4.2).

module top;
  bit s, go, x, q, u, v, seen, clk, t1, t2, t3, t4;
  bit [64:0] a;
  always @(posedge t1) begin assert #0 (0) else $display("r"); t2 = ~t2; end
  always #2 clk = ~clk;
  always_comb begin
    $display("p1 %b", go);
    seen = go;
    q = 0;
    if (s) q = 1;
    v = x;
  end
  always @(posedge t2) begin go = ~go; a[10 +: 28] <= ~a; t3 = ~t3; end
  always_comb begin
    x = 0;
    if (s) x = 1;
    $display("p2 %b", go);
    u = q ^ go;
  end
  always @(posedge clk) t1 = ~t1;
  always @(t3) begin a <= {16{8'h9f}}; t4 = ~t4; end
  always @(t4) go = ~go;
  initial begin
    #1;
    repeat (5) begin
      #2 $display("T%0t go=%b seen=%b u=%b", $time, go, seen, u);
    end
    $finish(0);
  end
  // CHECK: T3 go=0 seen=0 u=0
  // CHECK: T5 go=0 seen=0 u=0
  // CHECK: T7 go=0 seen=0 u=0
  // CHECK: T9 go=0 seen=0 u=0
  // CHECK: T11 go=0 seen=0 u=0
endmodule
