// RUN: not talos -O1 --native-scheduler=eval %s -o %t.exe 2>&1 | FileCheck %s
// RUN: talos -O1 %s -o %t.exe
// RUN: %t.exe | FileCheck %s --check-prefix=OUT

// The eval schedule has no body for a process that copies a queue. Asked for
// by name it is refused at that process; the default schedule runs the design.

module leaf(input int q[$]);
endmodule

module top;
  int q[$];
  // CHECK: eval-scheduler-queue-port-error.sv":[[@LINE+1]]:{{.*}} error: process cannot enter the eval schedule: it may trigger itself
  leaf l(q);
  initial begin
    q.push_back(3);
    // OUT: '{3}
    #1 $display("%p", l.q);
    $finish(0);
  end
endmodule
