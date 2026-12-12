// RUN: %target_clang %target_pic -c %S/Inputs/net-alias-compiled-loop.c -I%resource_dir/include -o %t.o
// RUN: talos -O3 --vpi=full %s %t.o -o %t.exe
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe 2>&1 | FileCheck %s --check-prefix=IDLE
// RUN: %t.exe +watch | FileCheck %s --match-full-lines

// A port connection gives a net two names. Writable VPI without a watch or a
// write keeps the compiled clock loop of such a design. A watch on both names
// reports every change of both, also when a callback writes one of them in
// between (IEEE 1800-2023 38.36.1, cbValueChange).
module leaf(inout wire [1:0] v);
endmodule

module top;
  import "DPI-C" context function void install();
  bit clk;
  bit [7:0] n;
  logic [1:0] d;
  wire [1:0] q;
  int sum;
  always #5 clk = !clk;
  always @(posedge clk) begin
    n <= n + 1;
    d <= n[1:0];
    sum <= sum * 3 + u.v;
  end
  assign q[0] = d[0];
  assign q[1] = d[1];
  leaf u(q);
  initial begin
    #52 if ($test$plusargs("watch")) install();
    #40 $display("end %0d %b %b", sum, q, u.v);
    $finish;
  end
endmodule

// IDLE: end 1476 00 00
// IDLE: aot_node_executions={{[1-9]}}

// CHECK: 55 q 1 1
// CHECK-NEXT: 55 u.v 1 1
// CHECK-NEXT: 65 q 2 2
// CHECK-NEXT: 65 u.v 1 1
// CHECK-NEXT: 65 q 1 1
// CHECK-NEXT: 65 u.v 1 1
// CHECK-NEXT: 75 q 3 3
// CHECK-NEXT: 75 u.v 3 3
// CHECK-NEXT: 85 q 0 0
// CHECK-NEXT: 85 u.v 0 0
// CHECK-NEXT: end 1473 00 00
