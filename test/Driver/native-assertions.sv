// RUN: talos -O3 %s -o %t.native
// RUN: not %t.native > %t.native.out 2>&1
// RUN: FileCheck %s --match-full-lines < %t.native.out
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: not %t.bytecode 2>&1 | diff -u %t.native.out -

module native_assertions;
  logic value = 0;
  logic unknown_value = 1'bx;
  logic action_result = 1;
  logic unknown_action_result = 0;

  task automatic capture_action(ref logic destination,
                                input logic sampled);
    destination = sampled;
    $display("mutating-action=%0d", sampled);
  endtask

  task automatic capture_unknown_action(ref logic destination,
                                        input logic sampled);
    $display("captured-unknown=%b", sampled);
    capture_action(destination, sampled);
  endtask

  initial begin
    assert (1'b1) $display("assert-pass");
    assert (1'b0) $display("wrong"); else $display("assert-fail");
    assume (1'b1) $display("assume-pass"); else $display("wrong");
    assume (1'b0) $display("wrong"); else $display("assume-fail");
    assume (1'b0);
    cover (1'b1) $display("cover-match");
    cover (1'b0) $display("wrong");
    assert (1'bz) $display("wrong"); else $display("z-fail");
    assert (unknown_value);

    repeat (2)
      assert #0 (value) $display("deferred-pass"); else
        $display("deferred-fail");
    repeat (2)
      assert #0 (1'b0);
    repeat (2) begin
      assert #0 (value) $display("queued-pass=%0d", value); else
        $display("queued-fail");
      value = !value;
    end
    assert #0 (value) $display("wrong"); else
      capture_action(action_result, value);
    assert #0 (1'b0) $display("wrong"); else
      capture_unknown_action(unknown_action_result, unknown_value);
    unknown_value = 0;
    value = 1;
    repeat (2)
      assert final (value) $display("final-pass"); else
        $display("wrong");
    #1 begin
      $display("action-result=%0d", action_result);
      $display("unknown-action-result=%b", unknown_action_result);
    end
    $finish;
  end
endmodule

// CHECK-NOT: {{.}}
// CHECK: ERROR: {{.*}}native-assertions.sv:{{[0-9]+}}: native_assertions: simulation time {{[0-9]+}}: immediate assertion failed.
// CHECK-NEXT: ERROR: {{.*}}native-assertions.sv:{{[0-9]+}}: native_assertions: simulation time {{[0-9]+}}: immediate assertion failed.
// CHECK-NEXT: ERROR: {{.*}}native-assertions.sv:{{[0-9]+}}: native_assertions: simulation time {{[0-9]+}}: immediate assertion failed.
// CHECK-NEXT: ERROR: {{.*}}native-assertions.sv:{{[0-9]+}}: native_assertions: simulation time {{[0-9]+}}: immediate assertion failed.
// CHECK-NEXT: $finish: {{.*}}native-assertions.sv:{{[0-9]+}}: simulation time 1
// CHECK-NEXT: assert-pass
// CHECK-NEXT: assert-fail
// CHECK-NEXT: assume-pass
// CHECK-NEXT: assume-fail
// CHECK-NEXT: cover-match
// CHECK-NEXT: z-fail
// The expression is evaluated when encountered, so changing value later does
// not turn the first site's selected failure into a pass.
// CHECK-NEXT: deferred-fail
// CHECK-NEXT: deferred-fail
// IEEE 1800-2023 16.4.1 (LRM 25111–25121, 25130–25135). Both iterations
// queue reports. The pass action retains its encounter-time input.
// CHECK-NEXT: queued-pass=1
// CHECK-NEXT: queued-fail
// Output arguments remain live references while the input argument is the
// value captured when the report was queued.
// CHECK-NEXT: mutating-action=0
// CHECK-NEXT: captured-unknown=x
// CHECK-NEXT: mutating-action=x
// CHECK-NEXT: final-pass
// CHECK-NEXT: final-pass
// CHECK-NEXT: action-result=0
// CHECK-NEXT: unknown-action-result=x
// CHECK-NOT: {{.}}
