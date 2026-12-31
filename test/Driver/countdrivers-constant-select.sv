// RUN: talos %s -o %t && %t | FileCheck %s

// D.2, 11.5.3. Changing an unselected bit cannot run always_comb.
module top;
  bit [1:0] d;
  wire [1:0] a = d;
  bit c;
  int runs;
  function automatic int ix(int n);
    $write("I");
    return n;
  endfunction
  always_comb begin
    c = $countdrivers(a[ix(1)]);
    if ($time) ++runs;
  end
  initial begin
    #1 $display("start");
    d[0] = 1;
    #1 $display("%b %0d", c, runs);
    d[1] = 1;
    #1 $display("%b %0d", c, runs);
  end
endmodule
// CHECK: start
// CHECK-NEXT: 0 0
// CHECK-NEXT: I0 1
