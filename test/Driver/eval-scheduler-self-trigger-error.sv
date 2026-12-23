// RUN: not talos -O1 --native-scheduler=eval %s -o %t.exe 2>&1 | FileCheck %s
// RUN: talos -O1 %s -o %t.exe
// RUN: %t.exe | FileCheck %s --check-prefix=OUT

// The eval schedule has no body for processes that trigger each other through
// strings. Asked for by name it is refused at such a process; the default
// schedule runs the design.

module top;
  string from, to;
  // CHECK: eval-scheduler-self-trigger-error.sv":[[@LINE+1]]:{{.*}} error: process cannot enter the eval schedule: it may trigger itself
  always_comb to = {from, "x"};
  always @(to) from = "a";
  initial begin
    #1 from = "b";
    // OUT: ax
    #1 $display("%s", to);
    $finish(0);
  end
endmodule
