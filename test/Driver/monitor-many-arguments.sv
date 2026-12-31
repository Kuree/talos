// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A write to the 65th argument leaves the 64th asleep (21.2.3).
// The mask keeps the output unchanged, so only the comparison calls pick.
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
// CHECK-NEXT: pick 1
// CHECK-NEXT: end
