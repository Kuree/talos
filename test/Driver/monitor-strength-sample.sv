// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t.opt && %t.opt | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.1.4, 21.2.3. One selection supplies both the
// strength to display and the value to compare with the next sample.
module top;
  wire [1:0] w = 2'b10;
  bit i;
  function automatic int index_of(bit v);
    $display("index %b", v);
    return v;
  endfunction
  initial begin
    $monitor("%% %0d %V", $time, w[index_of(i)]);
    #1 i = 1;
    #1 $finish(0);
  end
endmodule

// CHECK: index 0
// CHECK-NEXT: % 0 St0
// CHECK-NEXT: index 1
// CHECK-NEXT: % 1 St1
// CHECK-NOT: index
