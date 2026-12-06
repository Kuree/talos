// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.12.3–16.12.5 and 16.12.15 (lrm-2023.txt:
// 28905–28909, 28924–28935, 29808–29816) combine each branch's verdict.
module top;
  bit clk, request = 1, ack = 1, done, late_value;
  int early_passes, or_passes, and_failures, strong_failures;
  int weak_pair_passes, strong_pair_failures, early_and_passes;
  int both_failures, negated_failures;

  pending_or: assert property (@(posedge clk)
    request |-> (strong(ack ##3 late_value) or weak(ack ##4 late_value))) begin
      if (++or_passes != 1) $fatal(1, "duplicate or pass");
      $display("or pass count=%0d", or_passes);
    end else $fatal(1, "or failed");

  pending_and: assert property (@(posedge clk)
    request |-> (strong(ack ##3 late_value) and weak(ack ##4 late_value)))
    $fatal(1, "and passed"); else begin
      if (++and_failures != 1) $fatal(1, "duplicate and failure");
      $display("and fail count=%0d", and_failures);
    end

  early_or: assert property (@(posedge clk)
    request |-> (strong(ack ##1 done) or weak(ack ##4 late_value))) begin
      if (++early_passes != 1) $fatal(1, "duplicate early pass");
    end else $fatal(1, "early or failed");

  pending_strong: assert property (@(posedge clk)
    request |-> strong(ack ##3 late_value))
    $fatal(1, "strong passed"); else begin
      if (++strong_failures != 1) $fatal(1, "duplicate strong failure");
      $display("strong fail count=%0d", strong_failures);
    end

  pending_weak_pair: assert property (@(posedge clk)
    request |-> (weak(ack ##3 late_value) and weak(ack ##4 late_value)))
    begin
      if (++weak_pair_passes != 1) $fatal(1, "duplicate weak pair pass");
      $display("weak pair pass count=%0d", weak_pair_passes);
    end else $fatal(1, "weak pair failed");

  pending_strong_pair: assert property (@(posedge clk)
    request |-> (strong(ack ##1 done) and strong(ack ##4 late_value)))
    $fatal(1, "strong pair passed"); else begin
      if (++strong_pair_failures != 1) $fatal(1, "duplicate strong pair failure");
      $display("strong pair fail count=%0d", strong_pair_failures);
    end

  early_and: assert property (@(posedge clk)
    request |-> (strong(ack ##1 done) and weak(ack ##4 late_value))) begin
      if (++early_and_passes != 1) $fatal(1, "duplicate early and pass");
      $display("early and pass count=%0d", early_and_passes);
    end else $fatal(1, "early and failed");

  both_fail: assert property (@(posedge clk)
    request |-> (strong(ack ##1 late_value) or weak(ack ##1 late_value)))
    $fatal(1, "both failed branches passed"); else
      if (++both_failures != 1) $fatal(1, "duplicate definitive failure");

  negated: assert property (@(posedge clk)
    request |-> not (strong(ack ##1 done) or weak(ack ##4 late_value)))
    $fatal(1, "negated disjunction passed"); else
      if (++negated_failures != 1) $fatal(1, "duplicate negated failure");

  initial begin
    #1 clk = 1;
    #1 clk = 0; done = 1;
    $assertoff(0, pending_or, pending_and, early_or, pending_strong,
               pending_weak_pair, pending_strong_pair, early_and,
               both_fail, negated);
    #1 clk = 1;
    #1 $display("before end early=%0d or=%0d and=%0d strong=%0d", early_passes,
                or_passes, and_failures, strong_failures);
    $display("before end weak pair=%0d strong pair=%0d early and=%0d",
             weak_pair_passes, strong_pair_failures, early_and_passes);
    $display("before end both fail=%0d negated fail=%0d", both_failures,
             negated_failures);
    $finish;
  end
endmodule

// CHECK: before end early=1 or=0 and=0 strong=0
// CHECK-NEXT: before end weak pair=0 strong pair=0 early and=0
// CHECK-NEXT: before end both fail=1 negated fail=1
// CHECK-DAG: weak pair pass count=1
// CHECK-DAG: strong pair fail count=1
// CHECK-DAG: early and pass count=1
// CHECK-DAG: or pass count=1
// CHECK-DAG: and fail count=1
// CHECK-DAG: strong fail count=1
