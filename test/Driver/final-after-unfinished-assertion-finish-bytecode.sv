// RUN: talos -O1 --execution-tier=bytecode %s -o %t
// RUN: %t | FileCheck %s

// A $finish in the action of an assertion that is still unfinished at the end
// of simulation is not one from within a final procedure, so the final
// procedures still run (IEEE 1800-2023 9.2.3).
module top;
  bit clock, go;
  assert property (@(posedge clock) s_eventually go)
  else begin
    $display("unfinished");
    $finish(0);
  end
  initial begin
    #5 clock = 1;
    #5 $finish(0);
  end
  // CHECK: unfinished
  // CHECK-NEXT: first
  // CHECK-NEXT: second
  final $display("first");
  final $display("second");
endmodule
