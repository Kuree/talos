// REQUIRES: native-elf
// RUN: talos -O1 -fno-lto --top=top --vpi=off --two-state --static-specialization=off --mlir-timing %s -o %t 2> %t.log
// RUN: FileCheck %s --check-prefix=PARTITIONS < %t.log
// RUN: %llvm_dist/bin/llvm-objdump -d %t | FileCheck %s --check-prefix=CODE --implicit-check-not='{{[[:space:]](b|bl|callq?|jmpq?)[[:space:]].*<.*_unit_(0|1|2|3)>}}'
// RUN: %t | FileCheck %s --check-prefix=OUT

// The leaves give the native backend two objects. The functions are shared by
// the evaluators and remain calls at LLVM translation. A small function is
// copied into every object that calls it, so its callers inline it wherever
// it was placed: a pure one (shared, unit_0), one that keeps a local array in
// memory until it is optimized (mixed, unit_1), and ones that call other
// functions (wrapper, unit_3, calls inner, unit_2, which calls shared). The
// two objects split that chain, so whichever is extracted first, a later copy
// names a function that its new object defines. The owner still emits a
// copied function out of line. Static specialization is off so that the
// processes, not a generated eval form that keeps every call of mixed in one
// object, call the functions.
// PARTITIONS: talos backend timing: partition 0 LLVM optimization:
// PARTITIONS: talos backend timing: partition 1 LLVM optimization:
// CODE-DAG: <{{.*}}_unit_0>:
// CODE-DAG: <{{.*}}_unit_1>:
// CODE-DAG: <{{.*}}_unit_2>:
// CODE-DAG: <{{.*}}_unit_3>:
// OUT-DAG: leaf 0 -1223584835 3664293 -322930135
// OUT-DAG: leaf 31 -1223584814 4587814 -322929720

module leaf #(parameter int ID = 0)(input int x, output int value,
                                    output int lanes, output int other);
  always_comb value = shared(x + ID);
  always_comb lanes = mixed(x + ID);
  always_comb other = wrapper(x - ID);
  initial begin
    #1;
    $display("leaf %0d %0d %0d %0d", ID, value, lanes, other);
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

function automatic int mixed(input int x);
  int lanes[4];
  int a;
  for (int i = 0; i < 4; i++)
    lanes[i] = x >> (i * 8);
  a = 0;
  for (int i = 0; i < 4; i++)
    a = a * 31 + lanes[i];
  return a;
endfunction

function automatic int inner(input int x);
  return shared(x) ^ 32'h5bd1e995;
endfunction

function automatic int wrapper(input int x);
  return inner(x) + 1;
endfunction

module top;
  int pattern;
  wire [31:0] values[32], lanes[32], others[32];
  for (genvar i = 0; i < 32; i++) begin : g
    leaf #(.ID(i)) u(pattern, values[i], lanes[i], others[i]);
  end
  initial begin
    pattern = 123;
    #2;
    $finish;
  end
endmodule
