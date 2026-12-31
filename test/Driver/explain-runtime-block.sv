// RUN: %talos -O3 --vpi=off -emit-llvm %s -o %t.plain.ll 2>&1 | FileCheck %s --allow-empty --check-prefix=PLAIN
// RUN: %talos -O3 --vpi=off --explain-scheduler -emit-llvm %s -o %t.explained.ll 2>&1 | FileCheck %s
// RUN: cmp %t.plain.ll %t.explained.ll
// RUN: %talos -O3 --vpi=off --explain-scheduler %s -o %t 2>&1 | FileCheck %s
// RUN: %t | FileCheck %s --check-prefix=OUT

// --explain-scheduler names each block left to the runtime while the fast clock
// loop runs the rest, once per source place (even across multiple instances).
// A $urandom_range block runs in generated code and prints no remark. Nothing
// is printed without --explain-scheduler, and the generated code is identical.
// PLAIN-NOT: remark:
// CHECK: explain-runtime-block.sv:[[#@LINE+14]]:{{[0-9]+}}: remark: the fast clock loop leaves this block to the runtime: always process in top.genblk1[0].u: this operation has no generated code
// CHECK-NEXT: explain-runtime-block.sv:[[#@LINE+27]]:{{[0-9]+}}: remark: the fast clock loop leaves this block to the runtime: always process in top: this operation has no generated code
// CHECK-NEXT: explain-runtime-block.sv:[[#@LINE+27]]:{{[0-9]+}}: remark: the fast clock loop leaves this block to the runtime: always process in top: this operation has no generated code
// CHECK-NOT: remark:
// OUT: ok

class box_t;
  int acc;
  function int step(int x); acc = acc + x; return acc; endfunction
endclass

module queue_lane(input bit clk, input int d, output int q);
  int items[$];
  always @(posedge clk) begin
    items.push_back(d);
    if (items.size() > 2) q <= items.pop_front();
  end
endmodule

module top;
  import "DPI-C" function int abs(int x);
  bit clk;
  int count, qout[4], cout, dout, rout;
  box_t bx = new();
  always #5 clk = ~clk;
  always_ff @(posedge clk) count <= count + 1;
  for (genvar g = 0; g < 4; g++) queue_lane u(clk, count + g, qout[g]);
  always @(posedge clk) rout <= $urandom_range(10);
  always @(posedge clk) cout <= bx.step(count);
  always @(posedge clk) dout <= abs(-count);
  initial begin
    #100;
    if (count == 10 && dout == 9 && cout > 0) $display("ok");
    $finish;
  end
endmodule
