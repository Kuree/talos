// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: not talos -DWRITE %s -o %t 2>&1 | FileCheck %s --check-prefix=ERROR
// RUN: not talos -DREBIND %s -o %t 2>&1 | FileCheck %s --check-prefix=ERROR

class Box;
  int x = 2;
endclass
module top;
  Box g = new;
  function automatic void add(ref int dst, input int scale = 1, input int v = g.x);
    dst += scale * v;
  endfunction
  function automatic int resolve(input int d[]);
    Box t = new;
    Box a = t;
    Box b;
    int n = 0;
    b = a;
`ifdef REBIND
    b = g;
`endif
`ifdef WRITE
    add(.v(n), .dst(g.x));
`endif
    add(n, 1, g.x);
    add(.v(g.x), .dst(b.x));
    add(.dst(a.x));
    return d[0] + t.x + n;
  endfunction
  nettype int N with resolve;
  N w;
  assign w = 7;
  initial #1 $display("%0d %0d", w, g.x);
endmodule
// CHECK: 15 2
// ERROR: error: net resolution function 'top.resolve' changes an external object
// ERROR-NOT: error:
