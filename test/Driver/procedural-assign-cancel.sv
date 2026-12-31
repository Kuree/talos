// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The assignment keeps following its input after a normal return. A disable
// or kill stops updates, even through a finished child (9.6.2, 9.6.3, 9.7).
module top;
  int q[$] = '{1};
  int a[2];
  int named, killed, finished;
  process child;

  initial begin
    a[1] = 1;
    fork
      begin : worker
        assign named = q.size();
        #20;
      end
      begin
        child = process::self();
        force killed = a[1];
        #20;
      end
      begin
        assign finished = q.size();
      end
    join_none
    #1 $display("start %0d %0d %0d", named, killed, finished);
    disable worker;
    child.kill();
    q.push_back(2);
    a[1] = 3;
    #1 $display("cancel %0d %0d %0d", named, killed, finished);
    disable fork;
    q.push_back(3);
    #1 $display("fork %0d %0d %0d", named, killed, finished);
    // CHECK: start 1 1 1
    // CHECK-NEXT: cancel 1 1 2
    // CHECK-NEXT: fork 1 1 2
  end
endmodule
