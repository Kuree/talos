// RUN: talos -O3 -emit-sim %s | FileCheck %s --check-prefix=LOOP
// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 7.4.6, 11.4.5. Compare in array order, including X and Z,
// without expanding a pair of loads and a comparison per element.
// LOOP: simulation.ref.array_element
// LOOP: simulation.ref.array_element
// LOOP: simulation.logic.compare case_eq
// LOOP: cf.cond_br

module top;
  logic x[128:0], y[-3:125];
  initial begin
    #1 $display("%b %b", x === y, x == y);
    x[0] = 1'bz;
    $display("%b", x !== y);
    y[125] = 1'bz;
    $display("%b", x === y);
    x[111] = 0;
    y[14] = 1;
    $display("%b %b", x === y, x == y);
  end
endmodule

// CHECK:      1 x
// CHECK-NEXT: 1
// CHECK-NEXT: 1
// CHECK-NEXT: 0 0
