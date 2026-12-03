// RUN: talos --std=1800-2023 --top=top --vpi=read -O0 -emit-sim --mlir-print-debuginfo %s -o %t.read.mlir
// RUN: env TALOS_TEST_INPUT=%t.read.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitSymbolicTiming
// RUN: talos --std=1800-2023 --top=top --vpi=read -emit-slang --mlir-print-debuginfo %s | talos-opt --convert-slang-to-talos '--lower-talos-to-sim=vpi=read opt-level=0' --mlir-print-debuginfo -o %t.imported.mlir
// RUN: env TALOS_TEST_INPUT=%t.imported.mlir TALOS_TEST_VPI=read %obj_root/test/talos-design-database-dump-test --gtest_filter=GeneratedDesignDatabase.CompilationUnitSymbolicTiming
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=bytecode -DEXECUTE %s -o %t.bytecode && %t.bytecode
// RUN: talos --std=1800-2023 --top=top --vpi=full -O3 --execution-tier=native -DEXECUTE %s -o %t.native && %t.native

sequence lag(int n = 1, bit a, bit b);
  a ##n b;
endsequence

sequence leading(int n, bit a);
  ##n a;
endsequence

sequence same_bounds(int n, bit a, bit b);
  a ##[n:n] b;
endsequence

typedef shortint short_delay;
sequence range_bounds(short_delay n = 2, longint m = 2, bit a, bit b);
  a ##[n:m] b;
endsequence

sequence mixed_bounds(int n, bit a, bit b);
  a ##[0:n] b;
endsequence

sequence open_bounds(int n, bit a, bit b);
  a ##[n:$] b;
endsequence

sequence untyped_upper(int n, untyped m, bit a, bit b);
  a ##[n:m] b;
endsequence

sequence repeat_count(int n, bit a);
  a[*n];
endsequence

sequence matched_count(int n, bit a);
  int v;
  (a, v = 1)[*n];
endsequence

sequence goto_count(int n, bit a);
  a[->n];
endsequence

sequence repeat_range(int n, int m, bit a);
  a[=n:m];
endsequence

property next_bound(int n = 1, bit a);
  nexttime[n] a;
endproperty

property always_bounds(int n, bit a);
  always[n:n] a;
endproperty

property eventually_bounds(int n, int m, bit a);
  s_eventually[n:m] a;
endproperty

sequence star_delay(bit a, bit b);
  a ##[*] b;
endsequence

sequence plus_delay(bit a, bit b);
  a ##[+] b;
endsequence

sequence star_repeat(bit a);
  a[*];
endsequence

sequence plus_repeat(bit a);
  a[+];
endsequence

sequence computed_bound(int n, bit a, bit b);
  a ##(n + 1) b;
endsequence

bit clk_a, clk_b;
sequence same_clock(int n, bit a, bit b);
  @(posedge clk_a) a ##n @(posedge clk_a) b;
endsequence

sequence symbolic_handoff(int n, bit a, bit b);
  @(posedge clk_a) a ##n @(posedge clk_b) b;
endsequence

module top;
  sequence module_delay(int n, bit a, bit b);
    a ##n b;
  endsequence

  property module_next(int n, bit a);
    nexttime[n] a;
  endproperty

`ifdef EXECUTE
  bit clk, a = 1, b;
  int hits, early_hits;
  always #1 clk = !clk;
  cover sequence (@(posedge clk) lag(2, a, b)) hits++;
  cover sequence (@(posedge clk) lag(.a(a), .b(b))) early_hits++;
  initial begin
    #2 a = 0;
    #2 b = 1;
    #2 b = 0;
    #4;
    if (hits != 1 || early_hits != 0)
      $fatal(1, "incorrect bound after elaboration");
    $finish;
  end
`endif
endmodule
