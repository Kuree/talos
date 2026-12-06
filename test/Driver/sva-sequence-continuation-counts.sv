// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.9.2 permits an unbounded delay window and permits a
// nonconsecutive repetition to continue through false ticks (lrm-2023.txt:
// 25983–26032, 26771–26792). Later terms still have their own delays.
module top;
  bit clk, request = 1, occurrence, ack, done, late_request;
  int terminal_hits, consequent_passes, repetition_hits, failures;
  always #1 clk = ~clk;

  cover property (@(posedge clk) request ##[1:$] ack) terminal_hits++;
  assert property (@(posedge clk) request |-> strong(##[1:$] ack ##1 done))
    begin
      if (done) consequent_passes++;
    end else failures++;
  assert property (@(posedge clk) late_request |-> strong(##[1:$] ack ##1 done))
    else $display("pending strong failure");
  cover property (@(posedge clk) request ##1 occurrence[=2] ##2 ack ##1 done)
    repetition_hits++;

  initial begin
    #2 request = 0; occurrence = 1;
    #2 occurrence = 0;
    #2 occurrence = 1;
    #2 occurrence = 0;
    #2 ack = 1;
    #2 ack = 0; done = 1;
    #2 done = 0;
    $display("terminal=%0d consequent=%0d repetition=%0d failures=%0d",
             terminal_hits, consequent_passes, repetition_hits, failures);
    late_request = 1;
    #2 $finish;
  end
endmodule

// The done tick reports the earlier request and the current vacuous pass.
// The late request is still waiting for ack when simulation ends (16.12.2,
// lrm-2023.txt:28847–28852).
// CHECK-NOT: pending strong failure
// CHECK: terminal=1 consequent=2 repetition=1 failures=0
// CHECK-NEXT: pending strong failure
// CHECK-NOT: pending strong failure
