// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t.opt && %t.opt | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The bare time function is exempt from comparison (21.2.3). An explicit
// cast is an expression (6.24.1) and only its converted value counts.
module top;
  int n;
  initial begin
    $monitor("%0d %0d", $time, bit'($time));
    #1 n++;
    #2 n++;
    #1 n++;
    #1 $finish(0);
  end
endmodule

// CHECK: 0 0
// CHECK-NEXT: 1 1
// CHECK-NEXT: 4 0
// CHECK-NOT: {{^[0-9]}}
