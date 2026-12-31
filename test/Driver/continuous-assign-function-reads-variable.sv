// RUN: talos -O3 %s -o %t.native && %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 10.3.2: when an operand changes, the whole right-hand side is
// evaluated. c is an operand, although only the value of b in the body of the
// function can make a difference. b is none.

module top;
  bit [7:0] a, b, c, q, copy;
  int wakes;
  function automatic bit [7:0] offset(input bit [7:0] unused);
    return b;
  endfunction
  assign q = a + offset(c);
  always_comb copy = q;
  initial #1 forever @(q) wakes++;
  initial begin
    $monitor("%0t: %0d", $time, copy);
    #1 b = 9;
    #1 c = 1;
    #1 b = 0;
    #1 c = 2;
    #1 a = 3;
    #1 $display("%0d changes", wakes);
  end
endmodule

// CHECK: 0: 0
// CHECK-NEXT: 2: 9
// CHECK-NEXT: 4: 0
// CHECK-NEXT: 5: 3
// CHECK-NEXT: 3 changes
