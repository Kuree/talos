// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 9.2.2.2.1, 16.5.1. Calling a function that reads the
// sample adds no sensitivity to the live input. A separate read of that
// same input still contributes its own sensitivity.
module top;
  bit x;
  int a, b, runs, mixed;
  function automatic bit inner();
    return $sampled(x);
  endfunction
  function automatic bit outer();
    return inner();
  endfunction
  function automatic int both();
    return 2 * inner() + x;
  endfunction
  always_comb begin
    a = outer();
    runs++;
  end
  always_comb begin
    b = both();
    mixed++;
  end
  initial begin
    #2 x <= 1;
    $strobe("%0d %0d %0d %0d", a, runs, b, mixed);
    #3 #0 $display("%0d %0d %0d %0d", a, runs, b, mixed);
  end
endmodule

// CHECK: 0 1 1 2
// CHECK-NEXT: 1 2 3 3
