// RUN: talos -O3 --native-scheduler=generic %s -o %t
// RUN: env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t > %t.out 2> %t.log
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=WAITS < %t.log

// Both selects contribute to sensitivity (IEEE 1800-2023 9.2.2.2.1).
// Adjacent bits need one subscription to the net.
interface Bus;
  wire [7:0] w;
endinterface
module top;
  Bus b();
  bit [7:0] src;
  assign b.w = src;
  always_comb if ($time) $display("at %0d %b%b", $time, b.w[3], b.w[2]);
  initial begin
    #1 src = 1;
    #1 src = 5;
    #1 src = 13;
    #1 src = 29;
    #1 $finish;
  end
  // CHECK-NOT: at {{[0-9]}}
  // CHECK: at 2 01
  // CHECK-NEXT: at 3 11
  // CHECK-NOT: at {{[0-9]}}
  // WAITS: subscriptions_high_water=2{{ }}
endmodule
