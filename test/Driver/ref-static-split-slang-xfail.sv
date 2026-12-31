// XFAIL: *
// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// Syntax 13-1 in 13.3 permits ref static and the data type in separate
// declarations. Under 13.5.2 the formal aliases x, which has static lifetime.
module top;
  int x;
  task automatic set;
    ref static dst;
    int dst;
    dst = 9;
  endtask
  initial begin
    set(x);
    $display("%0d", x);
    // CHECK: 9
  end
endmodule
