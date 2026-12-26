// RUN: talos -O3 %s -o %t.exe && %t.exe | FileCheck %s
// RUN: talos -O1 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 9.4.2, 10.6.2: an assignment to a real variable that a force
// or an assign overrides changes nothing, so it is no event, and nor is an
// assign below a force. A write of NaN is an event only when it is stored.

module top;
  real forced, assigned, both;
  shortreal short_forced;
  int events[4];
  real nan;
  always @(forced) events[0]++;
  always @(assigned) events[1]++;
  always @(both) events[2]++;
  always @(short_forced) events[3]++;
  initial begin
    nan = $bitstoreal(64'h7ff8_0000_0000_0000);
    #1 force forced = 1.5; assign assigned = 1.5; force both = 1.5; force short_forced = 1.5;
    #1 forced = 2.5; assigned = 2.5; assign both = 2.5; short_forced = 2.5;
    #1 forced = nan; assigned = nan; both = nan; short_forced = nan;
    #1 $display("held %0d %0d %0d %0d", events[0], events[1], events[2], events[3]);
    release forced; deassign assigned; release short_forced;
    #1 forced = 3.5; assigned = 3.5; short_forced = 3.5;
    #1 $display("free %0d %0d %0d", events[0], events[1], events[3]);
    release both;
    #1 $display("both %.1f %0d", both, events[2]);
  end
endmodule

// CHECK: held 1 1 1 1
// CHECK-NEXT: free 2 2 2
// CHECK-NEXT: both 2.5 2
