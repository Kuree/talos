// RUN: talos -emit-sim %s -o - | FileCheck %s

// IEEE 1800-2023 9.4.2.2: the implicit event expression of always @* leaves
// out a variable the controlled statement declares, which does not exist when
// the process waits (6.21). Passing that variable by reference to a function
// keeps it inside the statement: the function returns before the statement
// goes on, and the reference cannot outlive the call (9.3.2, 13.5.2). The
// process waits on x alone.

module top;
  int x, y;
  function automatic int f(const ref int v);
    return v + 1;
  endfunction
  always @* begin
    automatic int t[2];
    t[0] = x;
    t[1] = 9;
    y = f(t[0]);
  end
  initial begin
    #1 x = 2;
    #1 $display("%0d", y);
  end
endmodule

// CHECK: simulation.storage.decl 0 in 1 : i32 design hierarchy "top.x"
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: %arg1: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}
// CHECK: simulation.suspend.change %arg1 to
// CHECK-NOT: simulation.suspend
// CHECK: simulation.argument_ref.from_ref
// CHECK-NOT: simulation.suspend
// CHECK-LABEL: simulation.func private @unit_2(
