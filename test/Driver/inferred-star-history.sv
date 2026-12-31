// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// The clock and gate determine when the history changes, including for
// a name in a discarded statement (9.4.2.2, 16.9.3).
module top;
  bit a, clk, enable;
  int live, dead;
  default clocking cb @(posedge clk); endclocking
  initial #0 forever @* begin
    if($past(a,1,enable)) live=$time;
  end
  initial #0 forever @* begin
    if(0) $display($past(a,1,enable));
    dead=$time;
  end
  initial begin
    #1 a=1;
    #1 clk=1;
    #1 clk=0; enable=1;
    #1 clk=1;
    #1 #0 $display("%0d %0d",live,dead);
    $finish(0);
  end
endmodule
// CHECK: 5 5
