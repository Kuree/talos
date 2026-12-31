// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Only bit 3 exists in these ranges. Only the indexed base executes
// when the procedure runs (11.5.1, 11.5.3, 9.2.2.2.1).
module top;
  bit [3:0] v;
  function automatic int ix(int i);
    $write("ix%0d ",i);
    return i;
  endfunction
  always_comb $display("%0d %b %b",$time, v[ix(3)+:ix(2)], v[ix(4):ix(3)]);
  initial begin
    #1 v[0]=1;
    #1 v[3]=1;
    #1 $finish(0);
  end
endmodule
// CHECK: ix3 0 00 00
// CHECK-NEXT: ix3 2 01 01
