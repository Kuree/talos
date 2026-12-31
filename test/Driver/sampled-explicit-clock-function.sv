// RUN: talos --std=1800-2023 -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --std=1800-2023 -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// RUN: not talos --std=1800-2023 -DBAD -emit-sim %s -o /dev/null 2>&1 | FileCheck %s --check-prefix=BAD

// The clock argument selects a history and never suspends a caller
// (IEEE 1800-2023 16.9.3). An actual delay is still an error.
module top;
  bit c;
  int x = 7;
  function automatic int prior();
    return $past(x, 1, , @(posedge c));
  endfunction
  initial begin
    #1 x = 11;
    #1 c = 1;
    #2 $display("%0d", prior());
  end
  final begin
`ifdef BAD
    #1;
`endif
    $display("%0d", $past(x, 1, , @(posedge c)));
  end
endmodule

// CHECK: 11
// CHECK-NEXT: 11
// BAD: error: statements that pass time are not allowed in this context
