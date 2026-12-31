// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a change that only the last one of many arguments reads
// evaluates the whole list once. The mask keeps the output unchanged.
module top;
  bit a, x, y, mask;
  function automatic bit pick(bit v);
    $display("pick %b", v);
    return v & mask;
  endfunction
  initial begin
    $monitor("M", a,a,a,a,a,a,a,a,a, a,a,a,a,a,a,a,a,a, a,a,a,a,a,a,a,a,a,
                  a,a,a,a,a,a,a,a,a, a,a,a,a,a,a,a,a,a, a,a,a,a,a,a,a,a,a,
                  a,a,a,a,a,a,a,a,a, pick(x), y & mask);
    #1 y = 1;
    #1 x = 1;
    #1 y = 0;
    #1 $display("end");
  end
endmodule

// CHECK: pick 0
// CHECK-NEXT: M
// CHECK-NEXT: pick 0
// CHECK-NEXT: pick 1
// CHECK-NEXT: pick 1
// CHECK-NEXT: end
