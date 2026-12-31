// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --two-state %s -o %t.two && %t.two | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t.vpi && %t.vpi | FileCheck %s
// RUN: talos -O3 --native-scheduler=generic %s -o %t.gen && %t.gen | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s
// RUN: talos -O3 --debug-check-wakeups %s -o %t.dbg && %t.dbg | FileCheck %s

// IEEE 1800-2023 9.7, 21.2.3: a monitor reading a process status evaluates only
// when the process handle or its status changes, not on idle time steps.
module top;
  process p, q;
  bit go;
  function automatic int mark();
    $write("!");
    return 0;
  endfunction
  initial begin
    fork
      begin
        p = process::self();
        wait (go);
      end
      begin
        q = process::self();
        wait (0);
      end
    join_none
    #1 $monitor("%0d %0d %0d %0d", $time, p.status(), q.status(), mark());
    #1;
    #1 p.suspend();
    #1;
    #1 p.resume();
    #1 go = 1;
    #1;
    #1 q.kill();
    #1;
    #1 $finish(0);
  end
endmodule

// CHECK: {{^}}!1 2 2 0{{$}}
// CHECK-NEXT: {{^}}!3 3 2 0{{$}}
// CHECK-NEXT: {{^}}!5 2 2 0{{$}}
// CHECK-NEXT: {{^}}!6 0 2 0{{$}}
// CHECK-NEXT: {{^}}!8 0 4 0{{$}}
// CHECK-NOT: {{.}}
