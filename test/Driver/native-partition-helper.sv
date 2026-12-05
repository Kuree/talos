// REQUIRES: native-elf
// RUN: talos -O1 -fno-lto --top=top --vpi=off --two-state --mlir-timing %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=PARTITIONS < %t.log
// RUN: %llvm_dist/bin/llvm-objdump -d %t | FileCheck %s --check-prefix=CODE --implicit-check-not='{{[[:space:]](b|bl|callq?|jmpq?)[[:space:]].*<.*_unit_0>}}'

// The leaves give the native backend two objects. The arithmetic function
// (unit_0) is shared by the evaluators and remains a call at LLVM translation.
// Its definition must be visible while both objects are optimized.
// PARTITIONS: talos backend timing: partition 0 LLVM optimization:
// PARTITIONS: talos backend timing: partition 1 LLVM optimization:
// CODE: <{{.*}}_unit_0>:

module leaf #(parameter int ID = 0)(input int x, output int value);
  always_comb value = shared(x + ID);
  initial begin
    #1;
    $display("leaf %0d %0d", ID, value);
  end
endmodule

function automatic int shared(input int x);
  int a;
  a = (x ^ (x >> 7)) + 32'h32db2647;
  a = (a ^ (a >> 11)) + 32'hbb723d91;
  a = (a ^ (a >> 17)) + 32'haf3475bd;
  a = (a ^ (a >> 3)) + 32'h561bc8d3;
  a = (a ^ (a >> 19)) + 32'hfea51433;
  a = (a ^ (a >> 9)) + 32'h426b88a9;
  a = (a ^ (a >> 15)) + 32'hcccb327d;
  a = (a ^ (a >> 2)) + 32'he93c064b;
  return a;
endfunction

module top;
  int pattern;
  wire [31:0] values[32];
  for (genvar i = 0; i < 32; i++) begin : g
    leaf #(.ID(i)) u(pattern, values[i]);
  end
  initial begin
    pattern = 123;
    #2;
    $finish;
  end
endmodule
