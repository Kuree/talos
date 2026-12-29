// RUN: talos -O3 %s -o %t.exe && env TALOS_RT_SIGNAL_DIAGNOSTICS=1 %t.exe > %t.out 2> %t.diag
// RUN: FileCheck %s < %t.out
// RUN: FileCheck %s --check-prefix=PLAN < %t.diag
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The runtime wakes only the reader of the triggered event, including
// when the state expires. Other clock edges stay compiled (10.3, 15.5.3).
module top;
  bit clk;
  int q;
  wire [15:0] y;
  for (genvar j = 0; j < 16; j++) begin : slot
    event e;
    assign y[j] = e.triggered;
  end
  always #4 clk = ~clk;
  always @(posedge clk) q <= q + 1;
  initial begin
    #401 ->slot[3].e;
    #0 $display("%0d %h", q, y);
    #400 $display("%0d %h", q, y);
    $finish(0);
  end
endmodule

// CHECK: 50 0008
// CHECK-NEXT: 100 0000
// PLAN: periodic_preparations={{[1-9][0-9]*}} {{.*}}periodic_slot_drains=0
