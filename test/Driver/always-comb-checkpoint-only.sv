// RUN: talos -O3 --fallback-report=%t.json %s -o %t
// RUN: FileCheck %s --check-prefix=PLAN < %t.json
// RUN: %t | FileCheck %s

// With no clock and only a runtime checkpoint, the generated scheduler
// would hand every activation straight back to the runtime.
// PLAN: "reason":"runtime-state-access"
// PLAN: "reason":"no-generated-executor"
class Box;
  int q[$];
endclass
module top;
  Box box = new;
  int x;
  always_comb box.q.push_back(x);
  initial begin
    #1 x = 42;
    #1 $display("last %0d", box.q[$]);
    $finish;
  end
  // CHECK: last 42
endmodule
