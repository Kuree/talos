// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A process and $monitor keep a shortreal across a wait
// (IEEE 1800-2023 6.12, 9.4, 21.2.3).
module top;
  shortreal sr = 0.0, seen;
  real r = 0.0;
  function automatic shortreal half(shortreal x);
    return x / 2;
  endfunction
  initial begin
    $monitor("%0d %.2f %.2f", $time, sr, r);
    #1 sr = 1.5;
    #1 r = 0.25;
    #1 sr = -2.5;
  end
  initial begin
    automatic shortreal sum = 0.5;
    automatic real wide = 0.5;
    for (int i = 0; i < 4; i++) begin
      sum = half(sum) + i;
      wide = wide / 2 + i;
      #1;
    end
    $display("%.5f %.5f", sum, wide);
    seen = sr;
    wait (sr != seen);
    $display("changed %.1f %.1f", seen, sr);
  end
  initial #5 sr = 7.5;
  initial #6 $finish(0);
endmodule

// CHECK: 0 0.00 0.00
// CHECK-NEXT: 1 1.50 0.00
// CHECK-NEXT: 2 1.50 0.25
// CHECK-NEXT: 3 -2.50 0.25
// CHECK-NEXT: 4.28125 4.28125
// CHECK-NEXT: changed -2.5 7.5
// CHECK-NEXT: 5 7.50 0.25
