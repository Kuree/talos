// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: not talos -O3 -DEXTERNAL %s -o %t.err 2>&1 | FileCheck %s --check-prefix=ERROR

// Both destinations are private to the resolver (6.6.7). The argument
// that supplies the second arm matters even when the first is local.
class Box;
  int x = 2;
endclass
module top;
  Box g = new;
  function automatic void add(Box lhs, Box rhs, int v);
    Box dst = v > 0 ? lhs : rhs;
    Box tmp = dst;
    tmp.x += v;
  endfunction
  function automatic int resolve(input int drivers[]);
    Box a = new, b = new;
    Box t = null;
    t = drivers[0] > 0 ? Box'(a) : b;
    t.x = drivers[0];
`ifdef EXTERNAL
    add(t, g, g.x);
`else
    add(t, drivers[0] > 0 ? b : a, g.x);
`endif
    return t.x;
  endfunction
  nettype int resolved with resolve;
  resolved n;
  assign n = 7;
  initial #1 $display("%0d %0d", n, g.x);
  // CHECK: 9 2
  // ERROR: error: net resolution function 'top.resolve' changes an external object
endmodule
