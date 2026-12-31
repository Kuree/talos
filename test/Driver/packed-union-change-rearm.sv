// RUN: talos -O0 %s -o %t && %t --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 %s -o %t.opt && %t.opt --converge-limit=12000 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc --converge-limit=12000 | FileCheck %s

// The blocks can rearm after their peer has finished both writes, including
// when the enable is read through a function (4.7, 7.3.1, 9.2.2.2.1).
// CHECK: 11 13 13 1 1
module top;
  typedef union packed { bit b; logic l; } U;
  U enable;
  bit [7:0] x, y, z;
  bit on, fx, fy;
  function automatic bit enabled();
    return enable.b;
  endfunction
  always_comb begin
    x = 2;
    if (enabled()) x = 11;
    z = y;
  end
  always_comb begin
    y = 4;
    if (on && x != 0) y = 13;
  end
  always @(posedge x[0]) fx = 1;
  always @(posedge y[0]) fy = 1;
  initial begin
    #1 enable.l = 0;
    #1 on = 1;
    #1 enable.l = 1;
    #2 $display("%0d %0d %0d %b %b", x, y, z, fx, fy);
    $finish(0);
  end
endmodule
