// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.6, 21.2.3: %p prints the literal null as it prints a
// null handle, and a monitor never displays because of it.
module top;
  int n;
  initial begin
    $display("%p|%s", null, $sformatf("%p", null));
    $monitor("%0d %p %0d", $time, null, n);
    #1;
    #1 n = 5;
    #1 $finish(0);
  end
endmodule

// CHECK: null|null
// CHECK-NEXT: 0 null 0
// CHECK-NEXT: 2 null 5
// CHECK-NOT: null
