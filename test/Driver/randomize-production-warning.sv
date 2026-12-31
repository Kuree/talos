// REQUIRES: z3
// RUN: talos -O0 %s -o %t 2>&1 | FileCheck %s --implicit-check-not='cannot all hold'
// RUN: %t | FileCheck %s --check-prefix=OUT
// RUN: talos -O3 --compile-threads=4 %s -o %t 2>&1 | FileCheck %s --implicit-check-not='cannot all hold'
// RUN: %t | FileCheck %s --check-prefix=OUT

// Each production is expanded three times. The two calls on the same
// line share a helper and must retain their own source columns.
module top;
  class A;
    rand bit x;
    constraint bad { x == 0; x == 1; }
  endclass
  class B extends A; endclass
  A a = new;
  int ok, count;
  initial begin
    randsequence(main)
      main: direct shared shared direct direct shared;
      direct: { ok += std::randomize() with { 0; }; };
      shared: { ok += a.randomize(); ok += a.randomize(); count++; };
    endsequence
    $display("ok %0d count %0d", ok, count);
  end
endmodule
// OUT: ok 0 count 3
// CHECK: :[[@LINE-7]]:23: warning: these constraints cannot all hold
// CHECK: :[[@LINE-7]]:23: warning: these constraints cannot all hold
// CHECK: :[[@LINE-8]]:44: warning: these constraints cannot all hold
