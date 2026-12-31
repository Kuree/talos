// RUN: not talos -emit-sim %s 2>&1 | FileCheck %s
// RUN: not talos -emit-sim -DTICK %s 2>&1 | FileCheck %s

class row;
  int field = 3;
endclass
module top;
  bit c;
  row r = new;
  function automatic int f(int i); return r.field + i; endfunction
  always @(posedge c)
`ifdef TICK
    $display("%0d", $past(f(0)));
`else
    for (int i = 0; i < 1; ++i)
      $display("%0d", $past(f(i)));
`endif
  initial begin
    #1 r.field = 9;
    #0 c = 1;
  end
endmodule

// CHECK: error: cannot sample 'row::field'
// CHECK-NOT: error:
