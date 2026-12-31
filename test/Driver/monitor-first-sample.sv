// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t.opt && %t.opt | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 4.4.2.9, 21.2.3. The first display counts as the
// Postponed evaluation, also for an argument that follows time.
module top;
  int n;
  function automatic int trace(int x);
    $display("read %0d", x);
    return x;
  endfunction
  initial begin
    #1 $monitor("value %0d", trace(n + int'($time)));
    #1 n = 4;
    #1 $finish(0);
  end
endmodule

// CHECK: read 1
// CHECK-NEXT: value 1
// CHECK-NEXT: read 6
// CHECK-NEXT: value 6
// CHECK-NOT: read
