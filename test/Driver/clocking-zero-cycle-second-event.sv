// RUN: talos -O0 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=full %s -o %t && %t | FileCheck %s
// RUN: talos -O0 --vpi=off %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=off %s -o %t && %t | FileCheck %s

// In each time step q changes, and changes again after the Observed region: the
// clocking block event has occurred and another one is pending. `##0` does not
// suspend then, so that it reads `marker` before its nonblocking assignment
// (IEEE 1800-2023 14.11, 4.4.2.4). `@(cb)` and `##1` wait for the second event
// (14.10). At 20 the `##0` runs before the first event and waits for it.
// CHECK: early 20 1 1
// CHECK-NEXT: cycle 10 1 2
// CHECK-NEXT: event 10 1 2
// CHECK-NEXT: woken 10 0 2
// CHECK-NEXT: zero 10 0 2
// CHECK-NOT: {{early|cycle|event|woken|zero}}

module top;
  bit [7:0] q;
  bit first, second;
  bit [4:0] marker;
  string line[5];
  default clocking cb @(q); endclocking
  clocking start @(first); endclocking

  initial repeat (2) begin
    #10 q <= 1;
    first <= ~first;
  end
  always begin
    @(start);
    q <= 2;
    second <= ~second;
  end

  initial begin
    @(first);
    @(first);
    marker[0] <= 1;
    ##0 line[0] = $sformatf("early %0t %b %0d", $time, marker[0], q);
  end
  initial begin
    @(second);
    marker[1] <= 1;
    ##1 line[1] = $sformatf("cycle %0t %b %0d", $time, marker[1], q);
  end
  initial begin
    @(second);
    marker[2] <= 1;
    @(cb) line[2] = $sformatf("event %0t %b %0d", $time, marker[2], q);
  end
  // Woken by the second clocking event itself.
  initial begin
    @(q);
    @(q);
    marker[3] <= 1;
    ##0 line[3] = $sformatf("woken %0t %b %0d", $time, marker[3], q);
  end
  initial begin
    @(second);
    marker[4] <= 1;
    ##0 line[4] = $sformatf("zero %0t %b %0d", $time, marker[4], q);
  end
  final foreach (line[i]) $display("%s", line[i]);
endmodule
