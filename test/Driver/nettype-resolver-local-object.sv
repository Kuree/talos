// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t && %t | FileCheck %s
// RUN: not talos -O3 -DEXTERNAL %s -o %t 2>&1 | FileCheck %s --check-prefix=ERROR
// RUN: not talos -O3 -DRECURSE %s -o %t 2>&1 | FileCheck %s --check-prefix=ERROR
// RUN: not talos -O3 -DSTREAM %s -o %t 2>&1 | FileCheck %s --check-prefix=ERROR

// Only the second argument is written. The receiver is private to this
// evaluation of the resolution function (6.6.7).
class Box;
  int x = 2;
  function void put(int n); x = n; endfunction
endclass
module top;
  Box g = new;
  function automatic void copy(Box src, Box dst);
    dst.x = src.x;
  endfunction
  function automatic void fill(Box src, Box dst);
    copy(src, dst);
  endfunction
`ifdef RECURSE
  function automatic void write_one(Box a, Box b, int level);
    if (level) write_one(b, a, level-1);
    else a.x = 7;
  endfunction
`endif
  function automatic int resolve(input int d[]);
    Box t;
    t = new;
    fill(g, t);
    t.put(t.x + d[0]);
`ifdef EXTERNAL
    fill(t, g);
`elsif STREAM
    {>>{g.x}} = d[0];
`elsif RECURSE
    write_one(t, g, 1);
`endif
    return t.x;
  endfunction
  nettype int N with resolve;
  N n;
  assign n = 7;
  initial #1 $display("%0d %0d", n, g.x);
endmodule

// CHECK: 9 2
// ERROR: error: net resolution function 'top.resolve' changes an external object
// ERROR-NOT: error:
