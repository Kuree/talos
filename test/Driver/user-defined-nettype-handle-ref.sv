// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: not talos -O3 -DREBIND %s -o %t.err 2>&1 | FileCheck %s --check-prefix=ERROR

// Forwarding a handle by reference can rebind the variable. A property
// update through a copy of the handle does not (6.6.7, 13.5.2).
class Box;
  int x = 2;
endclass
module top;
  Box g = new;
  function automatic void set_value(ref Box p);
    Box tmp = p;
    tmp.x = 7;
`ifdef REBIND
    p = g;
`endif
  endfunction
  function automatic void forward(ref Box p);
    set_value(p);
  endfunction
  function automatic int resolve(input int drivers[]);
    Box a = new;
    forward(a);
    a.x += g.x;
    return a.x + drivers[0];
  endfunction
  nettype int N with resolve;
  N n;
  assign n = 1;
  initial #1 $display("%0d %0d", n, g.x);
  // CHECK: 10 2
  // ERROR: error: net resolution function 'top.resolve' changes an external object
endmodule
