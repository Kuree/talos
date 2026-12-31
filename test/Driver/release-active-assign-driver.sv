// RUN: talos -O0 %s -o %t.o0
// RUN: %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3
// RUN: %t.o3 | FileCheck %s
// RUN: talos -O1 --native-scheduler=generic %s -o %t.generic
// RUN: %t.generic | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 10.6.1, 10.6.2: a release evaluates only the procedural assign
// that is active for the released variable. One that has lost this variable, but
// still drives another one, does not run.
module top;
  logic [7:0] x, y;
  int calls;
  function automatic logic [15:0] stamp();
    calls++;
    return 16'h0101 * $time;
  endfunction

  initial begin
    assign {x, y} = stamp();
    #1 deassign x;
    #1 force x = 99;
    #3 release x;
    // CHECK: deassigned 99 0 1
    #1 $display("deassigned %0d %0d %0d", x, y, calls);

    // Time 6.
    assign {x, y} = stamp();
    #1 assign x = 17;
    force x = 99;
    #1 release x;
    // The value of the constant shows at once.
    // CHECK-NEXT: replaced 17 6 2
    $display("replaced %0d %0d %0d", x, y, calls);
    #1 $display("replaced %0d %0d %0d", x, y, calls);
    // CHECK-NEXT: replaced 17 6 2

    // Time 9: another assign with a call takes x.
    assign x = $time;
    force x = 99;
    #1 release x;
    // CHECK-NEXT: taken 10 6 2
    #1 $display("taken %0d %0d %0d", x, y, calls);

    // Time 11: the shared assign still drives y.
    force y = 99;
    #1 release y;
    // CHECK-NEXT: kept 10 12 3
    #1 $display("kept %0d %0d %0d", x, y, calls);

    // Time 13: both variables of one assign at once.
    assign {x, y} = stamp();
    force {x, y} = 0;
    #1 release {x, y};
    // CHECK-NEXT: both 14 14 5
    #1 $display("both %0d %0d %0d", x, y, calls);
  end
endmodule
