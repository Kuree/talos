// REQUIRES: z3
// RUN: talos -O0 %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t 2>&1 | FileCheck %s --check-prefix=WARN --implicit-check-not=warning:
// RUN: %t | FileCheck %s

// IEEE 1800-2023 18.6.1. One call in the source stands for a call in each
// instance and in each specialization of a class. The warning is about the
// source, so it needs all of them to fail, and comes once.
class Box #(int N = 0);
  rand bit [3:0] x;
  function int some();
    return this.randomize() with { x == N; x == 1; };
  endfunction
  function int none();
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    return this.randomize() with { x == N; x == 9; };
  endfunction
endclass

module leaf #(parameter int N = 0);
  class C;
    rand bit [3:0] x;
    constraint k { x == N; x == 0; }
  endclass
  C c = new;
  bit y;
  initial begin
    #N;
    $display("class %0d %0d", N, c.randomize());
    $display("scope %0d %0d", N, std::randomize(y) with { N == 1; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("never %0d %0d", N, c.randomize() with { x == 2; x == 3; });
    // WARN: :[[#@LINE+1]]:{{[0-9]+}}: warning: these constraints cannot all hold
    $display("never %0d %0d", N, std::randomize(y) with { N == 5; });
  end
endmodule

module top;
  leaf #(1) a();
  leaf #(0) b();
  leaf #(2) c();
  Box #(1) one = new;
  Box #(2) two = new;
  initial #3 $display("box %0d %0d %0d %0d", one.some(), two.some(), one.none(), two.none());
endmodule

// CHECK: class 0 1
// CHECK-NEXT: scope 0 0
// CHECK-NEXT: never 0 0
// CHECK-NEXT: never 0 0
// CHECK-NEXT: class 1 0
// CHECK-NEXT: scope 1 1
// CHECK-NEXT: never 1 0
// CHECK-NEXT: never 1 0
// CHECK-NEXT: class 2 0
// CHECK-NEXT: scope 2 0
// CHECK-NEXT: never 2 0
// CHECK-NEXT: never 2 0
// CHECK-NEXT: box 1 0 0 0
