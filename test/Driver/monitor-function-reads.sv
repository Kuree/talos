// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor also follows what only the functions that it
// calls read: static variables of functions, and elements of containers behind
// const ref arguments (13.5.2) of nested calls.
module top;
  function automatic int see(const ref int v);
    return v;
  endfunction
  function automatic int see_twice(const ref int v);
    return see(v);
  endfunction
  function int step();
    int q[$], x, m[int];
    return q.size() + x;
  endfunction
  function automatic int element();
    return see_twice(step.q[0]);
  endfunction
  function automatic int entry();
    return see(step.m[1]) + see(step.x);
  endfunction
  int q[$] = '{1, 2};
  int fixed[3] = '{4, 5, 6};
  int i = 0;
  initial begin
    step.q = '{1};
    $monitor("%0d %0d %0d %0d", $time, element(), entry(), step());
    $fmonitor(1, "F %0d %0d %0d", $time, see_twice(q[i]), see(fixed[i]));
    #1 step.q[0] = 2;
    #1 step.x = 3;
    #1 step.m[1] = 4;
    #1 step.m[1] = 5;
    #1 q[0] = 9;
    #1 fixed[0] = 8;
    #1 i = 1;
    // Neither argument reads the first element now.
    #1 fixed[0] = 1;
    #1 fixed[1] = 7;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 1 0 1
// CHECK-NEXT: {{^}}F 0 1 4
// CHECK-NEXT: {{^}}1 2 0 1
// CHECK-NEXT: {{^}}2 2 3 4
// CHECK-NEXT: {{^}}3 2 7 4
// CHECK-NEXT: {{^}}4 2 8 4
// CHECK-NEXT: {{^}}F 5 9 4
// CHECK-NEXT: {{^}}F 6 9 8
// CHECK-NEXT: {{^}}F 7 2 5
// CHECK-NEXT: {{^}}F 9 2 7
// CHECK-NOT: {{[0-9]}}
