// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The declaration value keeps its packed range when read in a function
// and when selected directly (16.5.1).
module top;
  bit [0:7] d = 8'ha1;
  bit c;
  function automatic int f(int i); return d[i+:4]; endfunction
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d", $past(d[i+:4]), $past(f(i)));
  initial begin
    d = 8'h37;
    #1 c = 1;
    #1 c = 0;
    #1 c = 1;
  end
endmodule

// CHECK: 10 10
// CHECK-NEXT: 3 3
