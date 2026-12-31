// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s

module top;
  function automatic real sum(input real d[]);
    return d[0] + d[1];
  endfunction
  nettype real R with sum;
  real a = 1.0, b = 2.0;
  R w;
  assign w = a;
  assign w = b;
  int hits;
  initial begin
    #1;
    forever @(w) hits++;
  end
  initial begin
    #2 force w = -0.0;
    #1 a = 5.0;
    #1 b = 6.0;
    // CHECK: 8000000000000000 1
    #1 $display("%h %0d", $realtobits(w), hits);
    release w;
    // CHECK-NEXT: 11
    $display("%g", w);
    #1 force w = a;
    #1 a = 0.0;
    // CHECK-NEXT: 0 4
    #1 $display("%g %0d", w, hits);
    release w;
    // CHECK-NEXT: 6 5
    #1 $display("%g %0d", w, hits);
  end
endmodule
