// RUN: talos -O3 %s -o %t && %t 2>&1 | FileCheck %s --implicit-check-not=warning
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc 2>&1 | FileCheck %s --implicit-check-not=warning

// Both samples have key 7. Deleting it later in the slot cannot cause a
// read from the empty array (16.5.1).
module top;
  bit c;
  int a[int] = '{7:3};
  function automatic int read_key(int b[int]); return b[7]; endfunction
  always @(posedge c) $display("%0d %0d", $sampled(read_key(a)), $sampled(a[7]));
  initial begin
    #1 a[7] = 7;
    #0 c = 1;
    #1 c = 0;
    #1 a.delete();
    #0 c = 1;
  end
endmodule

// CHECK: 3 3
// CHECK-NEXT: 7 7
