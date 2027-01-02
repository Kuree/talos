// RUN: talos --two-state -emit-talos %s | FileCheck %s

// Two-state execution gives an expression the value Slang folded with four
// states unless X or Z reached it. Only then is the fold kept for uses that
// must be constant and withheld from execution.
module top #(parameter int P = 1, parameter logic [3:0] U = 4'bx) (
    output logic [15:0] v);
  function automatic int increment(int value);
    return value + 1;
  endfunction
  // CHECK: talos.sv.symbol.procedural_block
  initial begin
    // CHECK: talos.sv.expression.binary_op {{.*}} attributes {folded_constant = "2"
    v[P + 1] = 0;
    // The mask hides the unknown operand from the result.
    // CHECK: talos.sv.expression.binary_op {{.*}} attributes {elaborated_constant = "32'd3"
    v[3 + (U & 4'b0)] = 0;
    // CHECK: talos.sv.expression.conditional_op {{.*}} attributes {elaborated_constant = "4"
    v[U === 4'b0 ? 5 : 4] = 0;
    // The division gives X.
    // CHECK: talos.sv.expression.conditional_op {{.*}} attributes {elaborated_constant = "6"
    v[(1 / (P - 1)) === 0 ? 7 : 6] = 0;
    // CHECK: talos.sv.expression.call {{.*}} attributes {elaborated_constant = "8"
    v[increment(7)] = 0;
    // CHECK: talos.sv.expression.binary_op {{.*}} attributes {folded_constant = "9"
    v[$bits(v) - 7] = 0;
    // CHECK: talos.sv.expression.binary_op {{.*}} attributes {folded_constant = "10"
    v[$clog2(P + 7) + 7] = 0;
  end
endmodule
