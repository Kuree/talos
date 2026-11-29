// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t.exe 2> %t.plan
// RUN: FileCheck %s --check-prefix=PLAN < %t.plan
// RUN: env TALOS_RT_GC_THRESHOLD=1 %t.exe | FileCheck %s

// IEEE 1800-2023 6.16, 10.4.2: a string NBA is staged by one process while
// another process of the same slot allocates enough for the collector to run
// before the NBA region. The staged string must stay reachable until it is
// committed, so a root holding a managed value takes the runtime NBA queue,
// which roots it, rather than a static NBA accumulator.
module native_string_nba_gc;
  logic clk = 0;
  int cycles = 0, total = 0;
  string s = "start-of-string:";
  always #5 clk = ~clk;
  always @(posedge clk) s <= {s, "abcdefghijkl", string'(8'(cycles) + 8'd65)};
  always @(posedge clk) begin
    automatic string acc = "";
    for (int i = 0; i < 20; i++) acc = {acc, "zzzzzzzzzzzzzzzz"};
    total += acc.len();
    cycles <= cycles + 1;
    if (cycles == 8) begin
      $display("s=%s total=%0d", s, total);
      $finish;
    end
  end
endmodule

// PLAN-NOT: compiling again with the generic scheduler
// CHECK: s=start-of-string:abcdefghijklAabcdefghijklBabcdefghijklCabcdefghijklDabcdefghijklEabcdefghijklFabcdefghijklGabcdefghijklH total=2880
