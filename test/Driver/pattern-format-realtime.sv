// IEEE 1800-2023 21.2.1.6: %p prints $realtime with the precision that it has
// without a format, so that a time step below the default six digits shows.
// RUN: talos -O1 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s
module top;
  timeunit 1us;
  timeprecision 1fs;
  realtime saved;
  string format = "%p";
  initial begin
    #1fs;
    // CHECK: 0.000000001 0.000000001 0.000000001 0.000000001
    $display($realtime, " %p %0p %s", $realtime, $realtime,
             $sformatf(format, $realtime));
    saved = $realtime;
    // CHECK-NEXT: 0.000000 0.000000
    $display(saved, " %p", saved);
  end
endmodule
