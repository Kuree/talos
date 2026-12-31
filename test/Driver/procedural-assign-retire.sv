// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc
// RUN: %t.bc | FileCheck %s

// A call can supersede the evaluation that invoked it. Only surviving
// bits receive the result of the old call (4.9.2, 10.6).
module top;
  int a=1, b=8, d, f, x, y;
  function automatic int replace_d();
    if (a == 2) assign d=b;
    return a;
  endfunction
  function automatic int replace_f();
    if (a == 2) force f=b;
    return a;
  endfunction
  function automatic int end_x();
    if (a == 2) deassign x;
    return a;
  endfunction
  function automatic int end_y();
    if (a == 2) release y;
    return a;
  endfunction
  initial begin
    assign d=replace_d();
    force f=replace_f();
    assign x=end_x();
    force y=end_y();
    #1 $display("%0d %0d %0d %0d",d,f,x,y);
    a=2;
    #1 $display("%0d %0d %0d %0d",d,f,x,y);
    a=3;
    b=9;
    #1 $display("%0d %0d %0d %0d",d,f,x,y);
    // CHECK: 1 1 1 1
    // CHECK-NEXT: 8 8 1 1
    // CHECK-NEXT: 9 9 1 1
  end
endmodule
