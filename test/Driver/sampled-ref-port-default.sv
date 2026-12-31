// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A name in a called function and a direct read through a ref port have
// the same default as the actual variable (16.5.1).
module child(ref int d, input bit c);
  function automatic int f(int x); return d + x; endfunction
  always @(posedge c)
    for (int i = 0; i < 1; i++)
      $display("%0d %0d", $past(f(i)), $past(d));
endmodule
module top;
  bit c;
  int d = 3;
  child u(d,c);
  initial repeat (3) begin
    d++;
    #1 c = 1;
    #1 c = 0;
  end
endmodule

// CHECK: 3 3
// CHECK-NEXT: 4 4
// CHECK-NEXT: 5 5
