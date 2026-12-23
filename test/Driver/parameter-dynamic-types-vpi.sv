// RUN: not talos -O1 --vpi=full %s -o %t 2>&1 | FileCheck %s

// VPI has no parameter of a dynamic type to show, so one that run-time code
// reads is refused. One that only elaboration reads is accepted, as is one
// that nothing reads.
module top;
  // CHECK-NOT: error:
  localparam int unused[] = '{1, 2};
  localparam int counted[] = '{1, 2, 3};
  localparam int count = counted.size();
  // CHECK: parameter-dynamic-types-vpi.sv":[[#@LINE+1]]:18): error: a parameter of a dynamic array, queue or associative array type is not supported with VPI access; use --vpi=off
  localparam int values[] = '{4, 5};
  // CHECK-NOT: error:
  int index;
  initial $display("%0d %0d", count, values[index]);
endmodule
