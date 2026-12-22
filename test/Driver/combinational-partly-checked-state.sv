// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// The two-state copy of a process may check only some of the variables that
// it reads. An x in another one still reaches the result: arithmetic with an x
// operand is x (IEEE 1800-2023 11.4.3).
module top;
  typedef struct packed {
    logic [3:0] head;
    logic [0:1][3:0][0:9] matrix;
    logic [8:0] tail;
  } wide_t;
  wide_t in;
  bit [1:0] column;
  integer row;
  logic [15:0] a, b;
  logic [31:0] result;
  always_comb begin
    automatic wide_t copy = in;
    automatic logic [31:0] x = a;
    automatic logic [31:0] y = b;
    if (copy.matrix[0][column] > 2) begin end
    else for (int j = -1; j < 5; j++) begin end
    copy.matrix[1][1] = y ^ (copy.matrix[row][2][7] ^ x);
    result = x * 3 + y + (copy.matrix[0][3][6] * x);
  end
  initial begin
    a = 5;
    b = 77;
    column = 2;
    row = 2;
    in.matrix[0][3] = 'x;
    // CHECK: unknown {{x+$}}
    #1 $display("unknown %b", result);
    in = '0;
    // CHECK-NEXT: known 92
    #1 $display("known %0d", result);
    in.matrix[0][3][6] = 1;
    // CHECK-NEXT: known 97
    #1 $display("known %0d", result);
    in.matrix[0][3][6] = 'x;
    // CHECK-NEXT: unknown {{x+$}}
    #1 $display("unknown %b", result);
  end
endmodule
