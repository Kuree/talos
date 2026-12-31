// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 8.20, 21.2.3: $monitor prints only when a value displayed
// through a conditional branch or virtual method override changes.

module top;
  int x, y, u, v;
  bit sw;

  class Base;
    virtual function int get();
      return u;
    endfunction
  endclass

  class Derived extends Base;
    virtual function int get();
      return v;
    endfunction
  endclass

  Base a = new;
  Derived b = new;
  Base h = a;

  function automatic int pick();
    if (sw)
      return y;
    return x;
  endfunction

  initial begin
    $monitor("%0d %0d %0d", $time, pick(), h.get());
    #1 y = 2; v = 3;
    #1 x = 4;
    #1 sw = 1;
    #1 x = 6; v = 7;
    #1 u = 5;
    #1 h = b;
    #1 u = 8;
    #1 y = 9;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 0 0{{$}}
// CHECK-NEXT: {{^}}2 4 0{{$}}
// CHECK-NEXT: {{^}}3 2 0{{$}}
// CHECK-NEXT: {{^}}5 2 5{{$}}
// CHECK-NEXT: {{^}}6 2 7{{$}}
// CHECK-NEXT: {{^}}8 9 7{{$}}
// CHECK-NOT: {{.}}
