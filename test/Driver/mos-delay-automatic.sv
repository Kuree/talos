// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 %s -o %t.opt && %t.opt | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// Both the temporary and the result belong to this call (13.4.1, 13.4.2).
// The transition at time 9 uses the delay of 3.
// CHECK: 12 1
module top;
  bit drive;
  wire src = drive, y;
  int lag = 1, stamp;
  function automatic int copy(input int d);
    int tmp;
    tmp = d;
    return tmp;
  endfunction
  function automatic int setting();
    setting = copy(lag);
  endfunction
  nmos #(setting()) sw(y, src, 1'b1);
  always @(posedge y) stamp = $time;
  initial begin
    #4 lag = 3;
    #5 drive = 1;
    #1 lag = 7;
    #7 $display("%0d %b", stamp, y);
    $finish(0);
  end
endmodule
