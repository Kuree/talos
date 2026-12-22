// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// No scheduled event may remain once the final procedures have run (IEEE
// 1800-2023 9.2.3): the reports of unfinished assertions come before them, and
// what one schedules comes before the next.
module top;
  bit clk, go;
  int fails;
  assert property (@(posedge clk) s_eventually go)
  else begin
    fails++;
    $display("failure action");
  end
  initial begin
    #1 clk = 1;
    #1 $finish;
  end
  // CHECK: failure action
  // CHECK-NEXT: first fails=1
  // CHECK-NEXT: deferred
  // CHECK-NEXT: strobe
  // CHECK-NEXT: second fails=1
  final begin
    $strobe("strobe");
    $display("first fails=%0d", fails);
    assert #0 (0) else $display("deferred");
  end
  final $display("second fails=%0d", fails);
endmodule
