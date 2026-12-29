// RUN: talos -O3 %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=ROWS < %t.log

// A scalar store reaches only the fanout rows for its part of the array.
// The unselected element has no row (IEEE 1800-2023 9.2.2.2.1, 11.5.3).
module top;
  int a[16], sum;
  always_comb sum = a[0]+a[2]+a[4]+a[6]+a[8]+a[10]+a[12]+a[14];
  initial begin
    for (int i = 1; i <= 3; ++i) begin
      #1 a[i] = i;
    end
    #1 $display("sum %0d", sum);
    $finish;
  end
  // CHECK: sum 2
  // ROWS: aot_fanout_entries=1{{ }}
endmodule
