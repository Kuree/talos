// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The history of an indexed string takes both the string and its index
// from the selected tick. A loop index is automatic (16.5.1).
module top;
  bit c;
  int j;
  string a[2] = '{"a","b"};
  function automatic int f(int i); return a[i].getc(0); endfunction
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%s %0d", $past(a[i+j]), $past(f(i+j)));
  initial begin
    #1 c = 1;
    #1 c = 0; j = 1; a[1] = "y";
    #1 c = 1;
    #1 c = 0; a[1] = "z";
    #1 c = 1;
  end
endmodule

// CHECK: a 97
// CHECK-NEXT: a 97
// CHECK-NEXT: y 121
