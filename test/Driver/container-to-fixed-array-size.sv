// RUN: talos -O3 %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s
// RUN: not --status=19 %t +LONG 2>&1 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t
// RUN: not --status=19 %t 2>&1 | FileCheck %s
// RUN: not --status=19 %t +LONG 2>&1 | FileCheck %s

// A size error leaves every element untouched (7.6).
module top;
  int a[2] = '{8, 9}, d[] = '{1};
  task automatic give(output int v[$]); v = '{1, 2, 3}; endtask
  initial begin
    #1;
    if ($test$plusargs("LONG")) give(a);
    else a = d;
    $display("unexpected");
  end
  final $display("final %0d %0d", a[0], a[1]);
  // CHECK: container-to-fixed-array-size.sv:{{[0-9]+}}:{{[0-9]+}}: error: source and fixed array have different sizes
  // CHECK-NEXT: final 8 9
endmodule
