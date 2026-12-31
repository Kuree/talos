// RUN: talos -O0 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// An untaken read still waits for sample publication at the start of
// the next time step (9.4.2.2, 16.5.1).
module top;
  bit a;
  int last;
  initial #0 forever @* begin
    if (0) $display($sampled(a));
    last=$time;
  end
  initial begin
    #2 a=1;
    #1 #0 $display("%0d",last);
    #1 $finish(0);
  end
endmodule
// CHECK: 3
