// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=read %s -o %t.vpir && %t.vpir | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpif && %t.vpif | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: a $sampled read in a conditional branch,
// helper function, or virtual override tracks its live sources unconditionally
// and never loses consecutive time-step updates.
module top;
  int q[$] = '{1, 2, 3, 4};
  int m[int] = '{1: 10};
  int i, x = 5;
  bit enable, sel;

  function automatic int value();
    return $sampled(q[i]);
  endfunction

  class Base;
    virtual function int get();
      return 0;
    endfunction
  endclass

  class Derived extends Base;
    virtual function int get();
      return value();
    endfunction
  endclass

  Derived d = new;
  Base h = new;

  initial begin
    $monitor("%0d %0d %0d %0d %0d", $time, enable ? value() : 0, h.get(),
             sel ? $sampled(m[1]) : 0, sel ? $sampled(x) : 0);
    #1 enable = 1; h = d;
    #1 i = 1;
    #1 i = 2;
    #1 i = 3;
    #1;
    #1 sel = 1; m[1] = 20; x = 6;
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 0 0 0 0{{$}}
// CHECK-NEXT: {{^}}1 1 1 0 0{{$}}
// CHECK-NEXT: {{^}}3 2 2 0 0{{$}}
// CHECK-NEXT: {{^}}4 3 3 0 0{{$}}
// CHECK-NEXT: {{^}}5 4 4 0 0{{$}}
// CHECK-NEXT: {{^}}6 4 4 10 5{{$}}
// CHECK-NEXT: {{^}}7 4 4 20 6{{$}}
// CHECK-NOT: {{.}}
