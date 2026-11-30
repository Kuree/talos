// RUN: %talos -O3 --vpi=full %s -o %t.native && %t.native | FileCheck %s
// RUN: %talos -O3 --vpi=full --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 6.7.1, 7.3.2 and 16.5.1. A sampled union preserves
// overlapping members and the tag that was active before the clock edge.
typedef union { logic [3:0] a; logic [3:0] b; } plain_t;
typedef union tagged { logic [3:0] A; logic [7:0] B; } tagged_t;

module reader(input plain_t plain, input wire tagged_t value,
              input logic clk, input bit idx);
  assert property (@(posedge clk) plain.b[idx] && value.A[idx])
    $display("sampled union members passed");
  else $fatal(1, "incorrect sampled member");
endmodule

module top;
  plain_t plain;
  tagged_t value;
  bit clk, idx = 1;
  reader u(plain, value, clk, idx);
  initial begin
    plain.a = 4'd2;
    value = tagged A 4'd2;
    #4 clk = 1;
    plain.a = 0;
    value = tagged B 8'd0;
    idx = 0;
    #1 $finish;
  end
endmodule

// CHECK: sampled union members passed
