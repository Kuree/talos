// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// A process that returns from the action of an expect statement, or disables the
// task that holds it, continues in the Active region, behind the processes that
// the action woke, as after an action that ends normally (IEEE 1800-2023
// 4.4.2.6, 16.17).
module top;
  bit clock, x, y;
  always #5 clock = ~clock;
  always @(x) y = 1;
  task automatic wait_clock;
    expect (@(posedge clock) 1) begin
      x = 1;
      return;
    end
  endtask
  task disable_clock;
    expect (@(posedge clock) 1) begin
      x = 0;
      disable disable_clock;
    end
  endtask
  initial begin
    wait_clock;
    // CHECK: y=1
    $display("y=%b", y);
    y = 0;
    disable_clock;
    // CHECK: y=1
    $display("y=%b", y);
    $finish;
  end
endmodule
