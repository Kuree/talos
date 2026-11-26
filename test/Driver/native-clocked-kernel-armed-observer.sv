// RUN: talos -O3 --vpi=off --mlir-timing %s -o %t 2> %t.trace
// RUN: FileCheck %s < %t.trace

// `always @(a)` waits for its first event (IEEE 1800-2023 9.4.2), unlike
// always_comb (9.2.2.2.2). At -O3 without VPI it is reshaped body-first behind
// an armed bit before clocked kernels are fused, so kernel fusion sees the
// armed block and its arming copy. Both wait on a, which keeps its NBA. The
// block also reads c without waiting on it, which leaves c free to become a
// direct store, as it was before the block was armed.
// CHECK: talos armed event combinational: blocks=1
// CHECK: talos clocked kernel: {{.*}} members=1 eligible=1 retained=0
// CHECK: talos clocked kernel observed roots: observer={{.*}} roots={{[0-9]+}}

module native_clocked_kernel_armed_observer;
  logic clk = 0;
  logic [7:0] a = 0, c = 0, z;
  always #5 clk = ~clk;
  always_ff @(posedge clk) begin
    a <= a + 8'd1;
    c <= c + 8'd5;
  end
  always @(a) z = a + c;
  initial begin
    repeat (4) @(negedge clk);
    $display("a=%0d c=%0d z=%0d", a, c, z);
    $finish;
  end
endmodule
