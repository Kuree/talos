// RUN: talos -O3 --mlir-timing -GB=64 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=SPLIT
// RUN: talos -O3 --mlir-timing -GB=64 -DPAIR -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -GB=1024 -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE
// RUN: talos -O3 --mlir-timing -GB=1024 -DSLICE -emit-llvm %s -o %t.ll 2>&1 | FileCheck %s --check-prefix=WHOLE

// The two variables change on the same edge. Publishing both costs more
// than one wakeup. Even a watch on one bit can require publication of the
// entire nonblocking update (IEEE 1800-2023 9.4.2, 10.4.2).
// SPLIT: talos native eligibility: eligible=1 fully_eligible=0 cost_effective=1
// SPLIT: talos eval runtime-calendar eligibility: {{.*}} eligible=1
// WHOLE: talos native eligibility: eligible=1 fully_eligible=1 cost_effective=1

module wide_writer #(parameter B=64);
  bit c;
  int n, q[640], samples;
  bit [B-1:0] data;
  always #10 c = !c;
  always @(posedge c) n <= n + 1;
  for (genvar j = 0; j < 640; j++)
    always @(posedge c) q[j] <= q[j] + n + j;
  always @(posedge c) data <= {data[B-2:0], ~n[0]};
`ifdef PAIR
  bit [B-1:0] other;
  always @(posedge c) other <= other + 1;
  always @(data or other)
`elsif SLICE
  always @(data[0])
`else
  always @(data)
`endif
    #1 samples <= samples + data[0];
  initial begin
    #128 $display("%0d %0d %0d", n, q[639], samples);
    $finish(0);
  end
endmodule
