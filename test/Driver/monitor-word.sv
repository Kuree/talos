// RUN: talos -O3 -emit-sim %s -o - | FileCheck %s --check-prefix=IR
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The first argument can trigger a display before the comparison reaches
// the call. Otherwise the monitor takes the call's result from its second
// sample word, even when the call returns zero (IEEE 1800-2023 21.2.3).
module top;
  bit a;
  int n;
  function automatic int show(int x);
    $display("read %0d", x);
    return x;
  endfunction
  initial begin
    $monitor("%b %0d", a, show(n));
    #1 n = -1;
    #1 n = 0;
    #1 a = 1;
    #1 $finish(0);
  end
endmodule

// IR: simulation.monitor.sample 1
// CHECK: read 0
// CHECK-NEXT: 0 0
// CHECK-NEXT: read -1
// CHECK-NEXT: 0 -1
// CHECK-NEXT: read 0
// CHECK-NEXT: 0 0
// CHECK-NEXT: read 0
// CHECK-NEXT: 1 0
