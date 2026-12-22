// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O0 %s -o %t/o0
// RUN: %t/o0 | FileCheck %s
// RUN: talos --execution-tier=native -O3 %s -o %t/o3
// RUN: %t/o3 | FileCheck %s

// An array of nets may have a delay that is only known at run time, and each
// bit of its elements changes as in a net that is no array (IEEE 1800-2023
// 10.3.3, 28.16).
module top;
  int d = 3, fall = 4;
  logic x[3:0];
  logic [3:0] a[1:0];
  wire #(d) scalar[3:0];
  wire [3:0] #(d, fall) vector[1:0];
  wire [3:0] #(3, 4) fixed[1:0];
  wire #(d) plain_scalar;
  wire [3:0] #(d, fall) plain_vector;
  for (genvar i = 0; i < 4; i++) assign scalar[i] = x[i];
  for (genvar i = 0; i < 2; i++) begin
    assign vector[i] = a[i];
    assign fixed[i] = a[i];
  end
  assign plain_scalar = x[1];
  assign plain_vector = a[1];
  int differences;
  always #1
    #0 if (scalar[1] !== plain_scalar || vector[1] !== plain_vector ||
           ($time < 30 && fixed[1] !== plain_vector))
      differences++;
  initial begin
    x[2] = 0;
    #10 x[1] = 1;
    a[1] = 4'b0110;
    a[0] = 4'hf;
    // CHECK: x xxxx xxxx 0
    #2 $display("%b %b %b %b", scalar[1], vector[1], vector[0], scalar[2]);
    // CHECK-NEXT: 1 x11x 1111 0
    #1 #0 $display("%b %b %b %b", scalar[1], vector[1], vector[0], scalar[2]);
    // CHECK-NEXT: 0110 0110
    #1 #0 $display("%b %b", vector[1], fixed[1]);
    #20 d = 5;
    fall = 7;
    x[1] = 0;
    a[1] = 4'b1010;
    // CHECK-NEXT: 1 0110
    #4 $display("%b %b", scalar[1], vector[1]);
    // CHECK-NEXT: 0 1110
    #2 $display("%b %b", scalar[1], vector[1]);
    // CHECK-NEXT: 1010
    #2 $display("%b", vector[1]);
    // CHECK-NEXT: 0
    $display("%0d", differences);
    $finish(0);
  end
endmodule
