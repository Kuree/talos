// RUN: talos -O3 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: FileCheck %s < %t.native.out
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | diff -u %t.native.out -

`timescale 1ns/1ps
module native_computed_observer_activations;
  logic ref_left;
  logic ref_right;
  int ref_result;
  logic cancel_input;

  function automatic logic canceling_sample(input logic value);
    if (value)
      disable native_computed_observer_activations.callback_waiter;
    canceling_sample = value;
  endfunction

  task automatic observe_refs(
      ref logic left, ref logic right, output int result);
    wait (left && right);
    result = 42;
  endtask

  task automatic observe_automatic;
    logic left;
    logic right;
    left = 0;
    right = 0;
    fork
      begin
        #2;
        left = 1;
        right = 1;
        right = 0;
        #0.5;
        right = 1;
      end
    join_none
    // IEEE 1800-2023 9.4.3: the process tests the condition when it runs, so
    // a pulse that ends before is not seen.
    wait (left && right);
    $display("automatic-captures=%0d at %0t", right, $realtime);
    wait fork;
  endtask

  task automatic canceled_waiter;
    logic left;
    logic right;
    left = 0;
    right = 0;
    wait (left && right);
    $display("unexpected-canceled-wakeup");
  endtask

  initial begin
    ref_left = 0;
    ref_right = 0;
    #1;
    ref_left = 1;
    ref_right = 1;
    ref_right = 0;
    #0.5;
    ref_right = 1;
  end

  initial begin
    observe_refs(ref_left, ref_right, ref_result);
    $display("ref-captures=%0d:%0d at %0t", ref_result, ref_right, $realtime);
  end

  initial begin
    observe_automatic();
  end

  initial begin
    fork
      canceled_waiter();
    join_none
    #3;
    disable fork;
    wait fork;
    $display("canceled-cleanup");
  end

  initial begin
    cancel_input = 0;
    #4;
    cancel_input = 1;
  end

  initial begin : callback_waiter
    @(posedge canceling_sample(cancel_input));
    $display("unexpected-callback-wakeup");
  end

  initial begin
    #5;
    $display("callback-cancellation");
  end
endmodule

// CHECK: ref-captures=42:1 at 1500
// CHECK-NEXT: automatic-captures=1 at 2500
// CHECK-NEXT: canceled-cleanup
// CHECK-NEXT: callback-cancellation
// CHECK-NOT: unexpected
