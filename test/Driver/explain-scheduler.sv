// RUN: %talos -O2 --vpi=off %s -o %t.plain 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAIN
// RUN: %talos -O2 --vpi=off --explain-scheduler %s -o %t.explained 2>&1 | FileCheck %s
// RUN: cmp %t.plain %t.explained

// --explain-scheduler names each process that keeps the generated clock loop
// off for the whole design, and why, in the user's words. Nothing is printed
// without it, and the executable is the same byte for byte.
// PLAIN-NOT: remark:
// PLAIN-NOT: clock loop
// CHECK: explain-scheduler.sv:[[#@LINE+6]]:{{[0-9]+}}: remark: no fast clock loop for the whole design: initial process in explain_scheduler.dut: waits for a condition, a named event or an event with iff
// CHECK-NOT: remark:
module waiting(input bit clk, input bit go);
  int seen = 0;
  always @(posedge clk) seen <= seen + 1;
  initial begin
    wait (go);
    $display("go at %0d", seen);
  end
endmodule

module explain_scheduler;
  bit clk = 0, go = 0;
  int count = 0;
  always #5 clk = ~clk;
  waiting dut(.clk, .go);
  always @(posedge clk) begin
    count <= count + 1;
    if (count == 4)
      go <= 1;
    if (count == 9)
      $finish;
  end
endmodule
