// RUN: talos -emit-slang %s | talos-opt --test-talos-native-backend='scheduler=eval timing=true' -o /dev/null 2>&1 | FileCheck %s

// The two gates fuse into one region kernel, whose eval body drives their
// outputs with the fused drive_changed. Those drives change nets that $monitor
// watches (IEEE 1800-2023 21.2.3). The runtime does so here, as the monitor
// also watches an object, so the body runs at a runtime checkpoint, outside
// the generated hot closure, which cannot publish to a runtime waiter. A
// kernel with no eval body, which is its own direct activation, takes the same
// route; no design here reaches that shape with a runtime waiter, so its test
// is to be an MLIR one modeled on the simulation-statement-fusion-*-runtime
// tests.
// CHECK: talos eval checkpoint admission: actor={{[0-9]+}} function=[[KERNEL:__talos_region_kernel_[0-9_]+]] body=[[KERNEL]].__talos_eval_body_0 reason=runtime-state-access operation=simulation.driver.drive_changed
// CHECK: talos eval executor inventory: tier1=0 tier2=0 runtime_checkpoints=1
// CHECK-NOT: hot closure calls runtime

module top;
  reg a = 0;
  wire mid, y;
  not first(mid, a);
  not second(y, mid);
  class Box;
    int data;
    function int value();
      return data;
    endfunction
  endclass
  Box box = new;
  initial $monitor("%0t a=%b mid=%b y=%b %0d", $time, a, mid, y, box.value());
  initial begin
    #10 a = 1;
    #20 $finish;
  end
endmodule
