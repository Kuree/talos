// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 21.2.3, 25.9: replacing a virtual-interface monitor does not
// hide that interface's targets from another monitor that reads one through a
// function.
interface I;
  int x;
endinterface

module top;
  I a(), b();
  virtual I v;
  int q[$] = '{0};
  function automatic int read_b();
    return b.x;
  endfunction
  initial begin
    v = a;
    $monitor("old %0d", v.x);
    $monitor("%0d %0d %0d", $time, read_b(), q[0]);
    #1 b.x = 1;
    #1 b.x = 2;
    #1 q[0] = 3;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}0 0 0{{$}}
// CHECK-NEXT: {{^}}1 1 0{{$}}
// CHECK-NEXT: {{^}}2 2 0{{$}}
// CHECK-NEXT: {{^}}3 2 3{{$}}
// CHECK-NOT: {{.}}
