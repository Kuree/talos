// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// The end of the last program calls $finish (IEEE 1800-2023 24.3). The design
// still reacts to what the program did last in that time step, and no later
// time step runs.
module top;
  bit clk, x, y, seenX, seenDelayed, seenY, late;
  bit [7:0] count;
  test t(clk);
  always #5 clk = ~clk;
  always @(posedge clk) count <= count + 1;
  always @(x) begin seenX = 1; #0 seenDelayed = 1; end
  always @(y) seenY = 1;
  initial #36 late = 1;
  // CHECK: strobe x=1 y=1
  // CHECK-NEXT: 35 count=4 x:1 delayed:1 y:1 late:0
  final
    $display("%0t count=%0d x:%b delayed:%b y:%b late:%b", $time, count, seenX,
             seenDelayed, seenY, late);
endmodule

program test(input bit clk);
  initial begin
    repeat (4) @(posedge clk);
    $strobe("strobe x=%b y=%b", top.x, top.y);
    top.y <= 1;
    top.x = 1;
  end
endprogram
