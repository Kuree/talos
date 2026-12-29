// REQUIRES: native-elf
// RUN: talos -O3 --vpi=full %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t 2>&1 | FileCheck %s

// Only two edges write the string and schedule the update of len.
// The probe must precede the assignment to q, so that the source
// process still executes both assignments in order (4.6, 10.4.2).
// CHECK: end 16 4 q=11
// CHECK: talos-signal-diagnostics
// CHECK-SAME: aot_fallbacks=0 aot_checkpoints=2 aot_terminal_checkpoints=0
// CHECK-SAME: periodic_preparations={{[1-9][0-9]*}}

module top;
  bit clk;
  int q, len;
  string s;
  always #5 clk = !clk;
  always @(posedge clk) begin
    q <= q + 1;
    if (q == 3 || q == 11) begin
      s = $sformatf("q=%0d", q);
      len <= s.len();
    end
  end
  initial #160 begin
    $display("end %0d %0d %s", q, len, s);
    $finish(0);
  end
endmodule
