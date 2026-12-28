// RUN: talos -O3 --native-scheduler=eval --mlir-verify-each %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.log 2>&1
// RUN: FileCheck %s < %t.log
// RUN: FileCheck %s --check-prefix=ROUTE < %t.log

// The predicate reads the blocking write. The failure action sees the
// old NBA target. Both increments and the NBA happen once on every edge
// (IEEE 1800-2023 4.6, 10.4.2, 16.3, 21.3.3).
module top;
  bit clk;
  int n, prefix, suffix, q;
  always #5 clk = !clk;
  always @(posedge clk) n <= n + 1;
  always @(posedge clk) begin
    prefix++;
    q <= n;
    assert (prefix != 4) else $display("%s", $sformatf("hit %0d %0d", n, q));
    suffix += prefix;
  end
  initial begin
    #98 $display("end %0d %0d %0d", prefix, suffix, q);
    $finish(0);
  end
endmodule
// CHECK: hit 3 2
// CHECK-NOT: hit
// CHECK: end 10 55 9
// ROUTE: aot_fallbacks=0 aot_checkpoints=1 aot_terminal_checkpoints=
