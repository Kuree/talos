// RUN: talos -O3 --vpi=off --timescale=1ns/1ns %s -o %t.exe
// RUN: %t.exe | FileCheck %s

// IEEE 1800-2023 9.7: resume() makes a process that was suspended while it
// waited wait for its event expression again, so an event it missed is lost,
// and a wait condition or a finished expect (16.17) resumes it only if it holds
// now. Each process here is suspended from time 1 to time 12; its event occurs
// at time 3 and again at time 18.
// CHECK: true now 12
// CHECK-NEXT: expect passed 12
// CHECK-NEXT: iff 15
// CHECK-DAG: true once 18
// CHECK-DAG: change 18
// CHECK-DAG: event list 18
// CHECK-DAG: property 18
// CHECK-DAG: queue size 18
// CHECK-DAG: triggered 18
// CHECK-NOT: waits
module top;
  class C;
    int v;
  endclass
  C c = new;
  process p[string];
  bit clk, a, b, kept, off;
  int q[$];
  event e1, e2;
  always #5 clk = ~clk;

  initial begin
    fork
      begin p["kept"] = process::self(); wait (kept && c != null); $display("true now %0t", $time); end
      begin p["expect"] = process::self(); expect (@(posedge clk) a) $display("expect passed %0t", $time); end
      begin p["iff"] = process::self(); @(posedge clk iff q.size() < 9); $display("iff %0t", $time); end
      begin p["once"] = process::self(); wait (a && b); $display("true once %0t", $time); end
      begin p["change"] = process::self(); #0 @(a + b); $display("change %0t", $time); end
      begin p["list"] = process::self(); #0 #0 @(e2 or e1); $display("event list %0t", $time); end
      begin p["property"] = process::self(); #0 #0 #0 @(c.v); $display("property %0t", $time); end
      begin p["size"] = process::self(); #0 #0 #0 #0 wait (q.size() == 1); $display("queue size %0t", $time); end
      begin p["triggered"] = process::self(); #0 #0 #0 #0 #0 wait (e1.triggered); $display("triggered %0t", $time); end
    join_none
    #1 foreach (p[i]) p[i].suspend();
    #2 a = 1; b = 1; kept = 1; c.v = 3; q.push_back(1); ->e1;
    #5 a = 0; b = 0; q.push_back(2);
    #4 p["kept"].resume();
    #0 p["expect"].resume();
    #0 foreach (p[i]) p[i].resume();
    #6 a = 1;
    b = 1;
    #0 ->e1;
    #0 c.v = 4;
    #0 void'(q.pop_back());
    #10 foreach (p[i])
      if (p[i].status() != process::FINISHED) $display("%s waits", i);
    $finish(0);
  end
endmodule
