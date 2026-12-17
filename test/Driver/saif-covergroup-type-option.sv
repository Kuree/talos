// RUN: talos --saif=%t.saif -emit-sim %s -o - | FileCheck %s

// The type_option of a covergroup and of each coverpoint is an implicit
// structure (IEEE 1800-2023 19.10), not a declaration of the instance, so
// SAIF records none of them and two coverpoints no longer collide on one
// flattened name.

// CHECK: saif.bindings = [
// CHECK-SAME: signal = <name = "clk">
// CHECK-NOT: type_option
// CHECK-SAME: saif.output
module top;
  logic clk = 0;
  bit [1:0] v = 0;
  always #1 clk = ~clk;
  covergroup cg @(posedge clk);
    cp1 : coverpoint v;
    cp2 : coverpoint v[0];
  endgroup
  cg inst = new;
  initial begin
    repeat (2) @(negedge clk) v = v + 1;
    $display("%0.2f", inst.get_inst_coverage());
    $finish;
  end
endmodule
