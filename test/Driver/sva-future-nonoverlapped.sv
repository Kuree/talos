// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.9.3 and 16.12.7 (lrm-2023.txt:27223–27252,
// 28961–28969) end a nonoverlapped attempt on its consequent assertion clock
// and report it after the following global clock.
module top;
  bit gclk, clk, request = 1, data, disabled;
  bit never_falls = 1, late_disable, failure_seen, inactive_done;
  int failing_vacuous;
  int later, later_failures, control_hits, pulse_hits;
  global clocking gc @(posedge gclk); endclocking
  clocking observed @(posedge gclk);
    input #0 failure_seen;
  endclocking
  reactive_failure_reader reader();

  always @(posedge gclk)
    if ($time == 7) begin
      #0 inactive_done = 1;
    end

  delayed: assert property (@(posedge clk) request |=> $falling_gclk(data)) begin
    if ($time != 7) $fatal(1, "wrong global resolution time");
    later++;
  end else later_failures++;
  assert property (@(posedge clk) request |-> $steady_gclk(data))
    control_hits++; else $fatal(1, "the overlapped control failed");
  assert property (@(posedge clk) disable iff (disabled)
                   request |=> $falling_gclk(data))
    pulse_hits++; else $fatal(1, "an asynchronously disabled attempt failed");

  failing: assert property (@(posedge clk) disable iff (late_disable)
                              request |=> $falling_gclk(never_falls)) begin
    if ($time != 7) $fatal(1, "wrong vacuous resolution time");
    failing_vacuous++;
  end else begin
    failure_seen = 1;
    $display("failure time=%0d inactive=%0d", $time, inactive_done);
  end

  initial begin
    #1 clk = 1;
    #1 gclk = 1;
    #1 gclk = 0; clk = 0; data = 1; disabled = 1;
    #1 disabled = 0; request = 0;
    #1 clk = 1; data = 0;
    #1 $display("before global delayed=%0d failures=%0d control=%0d pulse=%0d",
                 later, later_failures, control_hits, pulse_hits);
    $assertkill(0, delayed);
    late_disable = 1;
    #1 gclk = 1;
    #1 $display("after global delayed=%0d failures=%0d control=%0d pulse=%0d",
                 later, later_failures, control_hits, pulse_hits);
    late_disable = 0;
    $display("late disable failing-vacuous=%0d", failing_vacuous);
    $finish;
  end
endmodule

// An explicit zero input skew samples in Observed (LRM 23100–23101).
// The program's zero delay reads live state in Re-Inactive (3570–3574).
program reactive_failure_reader;
  initial begin
    #7;
    #0 $display("failure reader time=%0d observed=%0d live=%0d",
                $time, top.observed.failure_seen, top.failure_seen);
    #2;
  end
endprogram

// CHECK: before global delayed=0 failures=0 control=1 pulse=0
// CHECK-NEXT: failure time=7 inactive=1
// CHECK-NEXT: failure reader time=7 observed=0 live=1
// CHECK-NEXT: after global delayed=2 failures=0 control=2 pulse=1
// CHECK-NEXT: late disable failing-vacuous=1
