// RUN: talos -O3 %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A fork reads every event the array holds, including in an untaken
// statement. Names in timing controls contribute nothing (9.4.2.2).
module top;
  event a,b;
  event q[$]='{a,b};
  int count, timed, d;
  initial #0 forever @* fork
    begin if(0) $display(q[0].triggered); count++; end
  join
  initial #0 forever @* fork
    begin if (0) wait(q[1].triggered); timed=d; end
  join
  initial begin
    #1 ->a; #1 ->b; #1 d=5;
    #1 $display("%0d %0d",count,timed);
    $finish(0);
  end
endmodule
// CHECK: 2 5
