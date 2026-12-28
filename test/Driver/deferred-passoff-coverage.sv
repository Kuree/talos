// RUN: talos --coverage=assertion %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --coverage=assertion --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// IEEE 1800-2023 20.11, 40.2.2. Suppressing a pass action leaves the
// success eligible for coverage, subject to cancellation (16.4.4).
module top;
  int calls;
  initial begin
    #1 $assertpassoff(0);
    a: assert #0 (1) $display("off %0d", ++calls);
    b: assert final (1) ;
    c: assert final (1) ;
    disable c;
    #1 $display("calls %0d covered %0d of %0d", calls,
                $coverage_get(20, 10, top), $coverage_get_max(20, 10, top));
  end
endmodule

// CHECK-NOT: off
// CHECK: calls 0 covered 2 of 3
