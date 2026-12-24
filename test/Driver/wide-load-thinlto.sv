// RUN: rm -rf %t.dir && mkdir %t.dir
// RUN: talos -O2 --execution-tier=native -flto --mlir-timing %s -o %t.dir/sim 2> %t.dir/log
// RUN: FileCheck %s --check-prefix=PARTITIONS < %t.dir/log
// RUN: %t.dir/sim | FileCheck %s

// The values of wide-load-before-write.sv in a design of several ThinLTO
// partitions, which LLD optimizes on its own: each leaf reads one of two
// variables, writes both, and uses the value under a condition. On AArch64
// processors such as Cortex-X925, LLVM moves the loads past the writes unless
// the link has the option that turns this off.
// PARTITIONS-DAG: partition 0 {{.*}}ThinLTO bitcode
// PARTITIONS-DAG: partition 1 {{.*}}ThinLTO bitcode

module leaf #(parameter int ID = 0)(output bit [255:0] sum);
  bit [255:0] a = ID, b = 1001, x = 50;
  int first = 1, used = 1;
  initial begin
    automatic bit [255:0] old;
    #1;
    repeat (3) begin
      if (first == 1) old = a; else old = b;
      a = x + 5;
      b = x + 9;
      if (used == 1) sum = old + x;
      first = first ^ 1;
      used = 4 - used;
      #10;
    end
  end
endmodule

// First each leaf gives ID + 50: 0 + .. + 31 + 32 * 50 = 2096. The third time
// it reads a = 55: 32 * 105 = 3360.
module top;
  wire [255:0] sums[32];
  for (genvar i = 0; i < 32; i++) begin : g
    leaf #(.ID(i)) leaf(sums[i]);
  end
  task automatic show;
    automatic bit [255:0] total = 0;
    foreach (sums[i]) total += sums[i];
    $display("total %0d", total);
  endtask
  initial begin
    #5 show;
    #20 show;
  end
endmodule

// CHECK: total 2096
// CHECK: total 3360
