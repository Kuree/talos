// RUN: talos --std=1800-2023 --vpi=off -O1 -fno-lto %s -o %t
// RUN: %t | FileCheck %s --match-full-lines

// IEEE 1800-2023 16.12.14 (lrm-2023.txt:29696–29710, 29746–29764)
// applies the enclosing abort when both abort conditions are true in the
// same slot, including a slot without an assertion clock edge.
module top;
  bit clk, accept_, reject_, request = 1, response;
  int nested_passes, nested_failures, reversed_passes, reversed_failures;
  int simple_passes;
  accept_outer: assert property (@(posedge clk)
    accept_on (accept_) reject_on (reject_) (request |=> response))
    nested_passes++; else nested_failures++;
  reject_outer: assert property (@(posedge clk)
    reject_on (reject_) accept_on (accept_) (request |=> response))
    reversed_passes++; else reversed_failures++;
  simple: assert property (@(posedge clk) request |=> !response)
    simple_passes++;

  initial begin
    #1 clk = 1;
    #1 clk = 0; accept_ = 1; reject_ = 1;
    #1;
    #1 $display("nested-pass=%0d nested-fail=%0d simple-pass=%0d",
                nested_passes, nested_failures, simple_passes);
    $display("reversed-pass=%0d reversed-fail=%0d",
             reversed_passes, reversed_failures);
    accept_ = 0; reject_ = 0;
    $assertoff(0, accept_outer, reject_outer, simple);
    #1 clk = 1;
    #1 $display("after edge nested=%0d,%0d reversed=%0d,%0d simple=%0d",
                nested_passes, nested_failures, reversed_passes,
                reversed_failures, simple_passes);
    // Both watches went idle after the first abort. A new attempt wakes them.
    $asserton(0, accept_outer, reject_outer);
    clk = 0;
    #1 clk = 1;
    #1 clk = 0; accept_ = 1; reject_ = 1;
    #1;
    #1 $display("rearmed nested=%0d,%0d reversed=%0d,%0d simple=%0d",
                nested_passes, nested_failures, reversed_passes,
                reversed_failures, simple_passes);
  end

  bit sync_clk, sync_condition, no_abort, no_other_abort;
  int sync_outer_pass, sync_outer_fail, sync_inner_pass, sync_inner_fail;
  int both_sync_pass, both_sync_fail, mixed_pass, mixed_fail;
  bit async_pulse;
  sync_outer: assert property (@(posedge sync_clk)
    sync_accept_on (sync_condition) reject_on (no_abort)
      accept_on (no_other_abort)
      (request |=> response)) sync_outer_pass++; else sync_outer_fail++;
  sync_inner: assert property (@(posedge sync_clk)
    accept_on (no_abort) sync_reject_on (sync_condition)
      reject_on (no_other_abort)
      (request |=> response)) sync_inner_pass++; else sync_inner_fail++;
  both_sync: assert property (@(posedge sync_clk)
    sync_accept_on (sync_condition) sync_reject_on (sync_condition)
      (request |=> response)) both_sync_pass++; else both_sync_fail++;

  mixed: assert property (@(posedge sync_clk)
    sync_accept_on (sync_condition) reject_on (async_pulse)
      (request |=> response)) mixed_pass++; else mixed_fail++;

  initial begin
    #10 sync_clk = 1;
    #1 sync_clk = 0; sync_condition = 1; async_pulse = 1;
    // The unconditional time step samples the inner asynchronous abort.
    // The enclosing synchronous accept waits for its clock (29708–29715).
    #1 sync_condition = 0; async_pulse = 0;
    #1 $display("sync pulse outer=%0d,%0d inner=%0d,%0d both=%0d,%0d",
                sync_outer_pass, sync_outer_fail, sync_inner_pass,
                sync_inner_fail, both_sync_pass, both_sync_fail);
    $display("mixed pulse=%0d,%0d", mixed_pass, mixed_fail);
    sync_condition = 1;
    $assertoff(0, sync_outer, sync_inner, both_sync, mixed);
    #1 sync_clk = 1;
    #1 $display("sync edge outer=%0d,%0d inner=%0d,%0d both=%0d,%0d",
                sync_outer_pass, sync_outer_fail, sync_inner_pass,
                sync_inner_fail, both_sync_pass, both_sync_fail);
    $display("mixed edge=%0d,%0d", mixed_pass, mixed_fail);
  end

  bit sample_clk, late_accept, inactive_reject;
  int sampled_pass, sampled_fail;
  sampled: assert property (@(posedge sample_clk)
    accept_on (late_accept) reject_on (inactive_reject) (request |=> response))
    sampled_pass++; else sampled_fail++;

  initial begin
    #20 sample_clk = 1;
    #1 sample_clk = 0;
    $assertoff(0, sampled);
    // 16.12.14 (29708–29715) uses the sample from before both updates.
    #1 sample_clk = 1; late_accept = 1;
    #2 $display("sampled pass=%0d fail=%0d", sampled_pass, sampled_fail);
    $finish;
  end
endmodule

// CHECK: nested-pass=1 nested-fail=0 simple-pass=0
// CHECK-NEXT: reversed-pass=0 reversed-fail=1
// CHECK-NEXT: after edge nested=1,0 reversed=0,1 simple=1
// CHECK-NEXT: rearmed nested=2,0 reversed=0,2 simple=1
// CHECK-NEXT: sync pulse outer=0,0 inner=0,0 both=0,0
// CHECK-NEXT: mixed pulse=0,1
// CHECK-NEXT: sync edge outer=1,0 inner=0,1 both=1,0
// CHECK-NEXT: mixed edge=0,1
// CHECK-NEXT: sampled pass=0 fail=1
