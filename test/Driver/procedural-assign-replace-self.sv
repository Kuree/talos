// RUN: talos -O3 %s -o %t && %t | FileCheck %s

// A new assign replaces the current one, even inside its RHS (10.6.1).
module top;
  int a = 1, b = 8, d;
  function automatic int f();
    if (a == 2) assign d = b;
    return a;
  endfunction
  initial begin
    assign d = f();
    #1 $display("%0d", d);
    a = 2;
    #1 $display("%0d", d);
    b = 9;
    #1 $display("%0d", d);
    a = 3;
    #1 $display("%0d", d);
    deassign d;
    a = 4;
    b = 10;
    #1 $display("%0d", d);
  end
  // CHECK: 1
  // CHECK-NEXT: 8
  // CHECK-NEXT: 9
  // CHECK-NEXT: 9
  // CHECK-NEXT: 9
endmodule
