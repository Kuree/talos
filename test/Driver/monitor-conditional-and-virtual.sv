// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// An index used only in an inactive branch still requests this step and
// the next, even for equal elements. Mark each evaluation to distinguish
// it from a change of the displayed values (16.5.1, 21.2.3).

module top;
  int x, y, u, v;
  bit sw;
  int q[$] = '{0, 0};
  int i;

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
      return y + $sampled(q[i]);
    return x;
  endfunction

  function automatic int mark();
    $write("!");
    return 0;
  endfunction

  initial begin
    $monitor("%0d %0d %0d %0d", $time, pick(), h.get(), mark());
    #1 i = 1;
    #1;
    #1;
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

// CHECK: {{^}}!0 0 0 0{{$}}
// CHECK-NEXT: {{^}}!!!!5 4 0 0{{$}}
// CHECK-NEXT: {{^}}!6 2 0 0{{$}}
// CHECK-NEXT: {{^}}!!8 2 5 0{{$}}
// CHECK-NEXT: {{^}}!9 2 7 0{{$}}
// CHECK-NEXT: {{^}}!!11 9 7 0{{$}}
// CHECK-NOT: {{.}}
