// RUN: talos -O0 --execution-tier=bytecode --vpi=off %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.6.2: disabling a task ends every activity it enabled. A
// fork child of the task ends too when it runs the disable itself, from a
// task it calls or from its own body, and the task's caller resumes after
// the call; 9.7: the child is KILLED. So does a child whose function disables
// the block that called its parent task. A kill is no deferred assertion
// flush point (16.4.2, 16.4.4): its pending report still matures.

// CHECK: first t=0 x=0 y=0 z=0 after=0
// CHECK: second t=1 w=0 v=0
// CHECK: later x=0 y=0 z=0 after=0 w=0 v=0 child=KILLED
// CHECK: deferred report t=20
// CHECK-NEXT: third t=21 u=0 r=1 late=KILLED
module top;
  int x = 0, y = 0, z = 0, after = 0, w = 0, v = 0, u = 0, r = 0;
  process child, late;
  task automatic leave(); disable forker; z = 3; endtask
  task automatic forker();
    fork
      begin child = process::self(); leave(); x = 1; end
      begin #3 y = 1; end
    join
    after = 1;
  endtask
  task automatic spawn(); fork begin disable outer; w = 1; end join v = 1; endtask
  task automatic outer(); spawn(); v = 2; endtask
  function automatic int stop(); disable top.P.B; return 1; endfunction
  task automatic third();
    fork
      begin
        late = process::self();
        check: assert #0 (u == 1) else $display("deferred report t=%0t", $time);
        void'(stop());
        u = 1;
      end
    join_none
    #5 u = 2;
  endtask
  initial begin : P
    #20;
    begin : B third(); end
    r = 1;
    #1 $display("third t=%0t u=%0d r=%0d late=%s", $time, u, r,
                late.status().name());
  end
  initial begin
    forker();
    $display("first t=%0t x=%0d y=%0d z=%0d after=%0d", $time, x, y, z, after);
    #1 outer();
    $display("second t=%0t w=%0d v=%0d", $time, w, v);
    #10 $display("later x=%0d y=%0d z=%0d after=%0d w=%0d v=%0d child=%s", x,
                 y, z, after, w, v, child.status().name());
  end
endmodule
