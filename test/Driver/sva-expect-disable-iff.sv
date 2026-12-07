// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.12 and 16.17 (lrm-2023.txt:28825–28829,
// 32694–32701) give a disabled expect neither result nor caller resumption.
module top;
  bit clk;
  bit shared_reset, default_reset = 1, clean_reset;
  bit disable_failure, initially_disabled = 1;
  int shared_actions, shared_continuations;
  default disable iff (default_reset);

  plain_expect plain(clk);
  // The default still applies to concurrent assertions in this scope.
  cover property (@(posedge clk) 1'b1)
    $fatal(1, "a default-disabled concurrent assertion reported");

  task automatic shared_statement;
    expect (@(posedge clk) disable iff (shared_reset) 1'b1 ##1 1'b1) begin
      if (++shared_actions != 1) $fatal(1, "unexpected extra shared pass");
      $display("shared pass time=%0d", $time);
    end else $fatal(1, "unexpected shared failure");
    if (++shared_continuations != 1) $fatal(1, "unexpected shared resume");
    $display("shared resumed time=%0d", $time);
  endtask

  initial shared_statement();
  initial #5 shared_statement();

  initial begin
    expect (@(posedge clk) disable iff (clean_reset) 1'b1 ##1 1'b1)
      $display("clean time=%0d", $time);
    else $fatal(1, "the other process's disable canceled clean expect");
  end

  initial begin
    expect (@(posedge clk) 1'b1 ##1 1'b0)
      $fatal(1, "unexpected pass");
    else $display("failed time=%0d", $time);
    $display("failure resumed time=%0d", $time);
  end

  initial begin
    expect (@(posedge clk) disable iff (disable_failure) 1'b1 ##1 1'b0)
      $fatal(1, "disabled failure attempt passed");
    else $fatal(1, "disabled failure attempt failed");
    $fatal(1, "disabled failure attempt unblocked");
  end

  initial begin
    expect (@(posedge clk) disable iff (initially_disabled) 1'b1 ##1 1'b1)
      $fatal(1, "initially disabled attempt passed");
    else $fatal(1, "initially disabled attempt failed");
    $fatal(1, "initially disabled attempt unblocked");
  end

  // The default applies to concurrent assertions (LRM 32213–32215).
  // Expect is a procedural blocking statement (LRM 32685–32687).
  initial begin
    expect (@(posedge clk) 1'b1 ##1 1'b1)
      $display("first default-context pass time=%0d", $time);
    else $fatal(1, "inherited disable affected expect");
    $display("first default-context resumed time=%0d", $time);
  end

  initial begin
    #5;
    expect (@(posedge clk) 1'b1 ##1 1'b1)
      $display("default pass time=%0d", $time);
    else $fatal(1, "inherited disable affected the later expect");
    $display("default resumed time=%0d", $time);
  end

  initial begin
    #1 clk = 1;
    #1 clk = 0; shared_reset = 1;
    initially_disabled = 0;
    #1 shared_reset = 0; disable_failure = 1;
    #1 clk = 1;
    #1 clk = 0; disable_failure = 0;
    #2 clk = 1;
    #1 clk = 0;
    #2 clk = 1;
    #1 clk = 0;
    // The blocked callers place no work in the empty time queue.
    $display("end time=%0d shared=%0d resumed=%0d",
             $time, shared_actions, shared_continuations);
  end
endmodule

module plain_expect(input bit clk);
  initial expect (@(posedge clk) 1'b1 ##1 1'b1)
    $display("plain time=%0d", $time);
  else $fatal(1, "plain expect failed");
endmodule

// CHECK-DAG: clean time=4
// CHECK-DAG: failed time=4
// CHECK-DAG: failure resumed time=4
// CHECK-DAG: plain time=4
// CHECK-DAG: first default-context pass time=4
// CHECK-DAG: first default-context resumed time=4
// CHECK-DAG: shared pass time=10
// CHECK-DAG: shared resumed time=10
// CHECK-DAG: default pass time=10
// CHECK-DAG: default resumed time=10
// CHECK: end time=11 shared=1 resumed=1
