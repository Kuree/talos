// REQUIRES: native-elf
// RUN: talos -O3 --top=top --vpi=off --mlir-timing %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=PARTITIONS < %t.log
// RUN: %t | FileCheck %s --check-prefix=OUT

// A clocked block that seldom calls the runtime has a route dispatcher, which
// is inlined at each call that can enter the block's two-state body. The
// blocks and the clock loop are in several objects. Every object that calls a
// dispatcher has a private copy of it for the inliner, so that no object emits
// one out of line for the others. The count is the 32 dispatchers and a few
// helpers of the clock loop.
// PARTITIONS: talos backend timing: helpers with private copies: 3{{[2-9]}}
// PARTITIONS: talos backend timing: partition 0 LLVM optimization:
// PARTITIONS: talos backend timing: partition 1 LLVM optimization:

// Each block reports once, at its own cycle.
// OUT-COUNT-32: unit {{[0-9]+}}: count 20 sum
// OUT-NOT: unit
// OUT: total 4968deff

module unit #(parameter int ID = 0)(input logic clock, input logic [31:0] in,
                                    output logic [31:0] sum);
  logic [15:0] count = 0;
  string text;
  initial sum = ID;
  always @(posedge clock) begin
    count <= count + 1;
    sum <= {sum[30:0], sum[31]} + (in ^ ID);
    if (count == 20) begin
      text = $sformatf("unit %0d: count %0d sum %h", ID, count, sum);
      $display("%s", text);
    end
  end
endmodule

module top;
  logic clock = 0;
  logic [31:0] in = 1;
  wire [31:0] sums[32];
  logic [31:0] total;
  for (genvar i = 0; i < 32; i++) begin : g
    unit #(.ID(i)) u(clock, in, sums[i]);
  end
  always #5 clock = ~clock;
  always @(posedge clock) in <= in * 5 + 3;
  initial begin
    #1000;
    total = 0;
    foreach (sums[i]) total = total ^ sums[i];
    $display("total %h", total);
    $finish;
  end
endmodule
