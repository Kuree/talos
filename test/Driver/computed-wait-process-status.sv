// RUN: talos -O1 %s -o %t && %t | FileCheck %s

// IEEE 1800-2023 9.4.3, 9.7: a wait condition or event expression reading the
// status() of a process, itself, through a function or method, or through a
// class property, is evaluated again when that process finishes, is killed by
// kill() or a disable, is suspended or resumed, or waits again; a waiter it
// wakes runs before the nonblocking assignments of that time.

module top;
  process p, q, r, s, d, w, c;
  int x;
  event e, f;
  class G;
    process h;
    function bit done();
      return h != null && h.status() == process::FINISHED;
    endfunction
  endclass
  G g = new;
  function automatic bit ended(process z);
    return z.status() == process::FINISHED || z.status() == process::KILLED;
  endfunction
  initial begin
    fork begin p = process::self(); #3; end join_none
    #0 wait (p.status() == process::FINISHED);
    $display("%0t finished x=%0d", $time, x);
  end
  initial #3 x <= 1;
  initial begin
    fork begin q = process::self(); #100; end join_none
    #0 wait (q.status() == process::KILLED);
    $display("%0t killed", $time);
  end
  initial #4 q.kill();
  initial begin
    fork begin r = process::self(); @f; end join_none
    #0 wait (r.status() == process::SUSPENDED);
    $display("%0t suspended", $time);
    wait (r.status() == process::WAITING);
    $display("%0t waiting again", $time);
  end
  initial begin #5 r.suspend(); #1 r.resume(); end
  initial begin
    fork begin s = process::self(); #7; end join_none
    #0 wait (ended(s));
    $display("%0t function", $time);
  end
  initial begin : blk
    fork begin d = process::self(); #100; end join_none
    #100;
  end
  initial #8 disable blk;
  initial begin
    #0 wait (d.status() == process::KILLED);
    $display("%0t disabled", $time);
  end
  initial begin
    fork begin g.h = process::self(); #9; end join_none
    #0 wait (g.done());
    $display("%0t method", $time);
  end
  initial begin
    fork begin w = process::self(); @e; #1; end join_none
    #10 -> e;
    wait (w.status() == process::WAITING);
    $display("%0t blocked", $time);
  end
  initial begin
    fork begin c = process::self(); #11; end join_none
    #0 @(c.status());
    $display("%0t changed %0d", $time, c.status());
  end
endmodule

// CHECK: 3 finished x=0
// CHECK-NEXT: 4 killed
// CHECK-NEXT: 5 suspended
// CHECK-NEXT: 6 waiting again
// CHECK-NEXT: 7 function
// CHECK-NEXT: 8 disabled
// CHECK-NEXT: 9 method
// CHECK-NEXT: 10 blocked
// CHECK-NEXT: 11 changed 0
