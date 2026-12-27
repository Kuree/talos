// RUN: rm -rf %t.plain %t.explained && mkdir %t.plain %t.explained
// RUN: %talos -O2 --vpi=off %s -o %t.plain/sim 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAIN
// RUN: %talos -O2 --vpi=off --explain-scheduler %s -o %t.explained/sim 2>&1 | FileCheck %s
// RUN: cmp %t.plain/sim %t.explained/sim

// --explain-scheduler names each process that keeps the generated clock loop
// off for the whole design, and why, in the user's words. Nothing is printed
// without it, and the executable is the same byte for byte. Both have the same
// file name, because the signature of a macOS executable contains it.
// PLAIN-NOT: remark:
// PLAIN-NOT: clock loop
// CHECK: explain-scheduler.sv:[[#@LINE+12]]:{{[0-9]+}}: remark: no fast clock loop for the whole design: initial process in explain_scheduler.dut: waits for a condition, an event with iff or an event list containing a named event
// CHECK-NEXT: explain-scheduler.sv:[[#@LINE+12]]:{{[0-9]+}}: remark: {{.*}}waits for a condition
// CHECK-NOT: remark:
module waiting(input bit clk, input bit go);
  int seen = 0;
  always @(posedge clk) seen <= seen + 1;
  int calls = 0;
  function bit changed(bit value);
    calls++;
    return value;
  endfunction
  initial begin
    @(changed(go));
    @(changed(clk));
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
