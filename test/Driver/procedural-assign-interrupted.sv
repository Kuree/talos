// RUN: talos -O3 %s -o %t.native
// RUN: %t.native | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// The process dies after reading obj.x, before its wait can be armed.
// An unrelated assignment must only follow q (4.9.2, 9.7).
class Box;
  int x;
endclass
module top;
  Box obj;
  process child;
  int q[$] = '{10};
  int d, z, done;

  function automatic int stop();
    int value = obj.x;
    child.kill();
    return value;
  endfunction
  function automatic int get();
    return q[0];
  endfunction

  initial begin
    obj = new;
    fork
      begin
        child = process::self();
        assign z = stop();
        done = 1;
      end
    join
    assign d = get() + int'($time);
    #1 obj.x = 1;
    #1 $display("%0d %0d", d, done);
    q[0] = 30;
    #1 $display("%0d", d);
    // CHECK: 10 0
    // CHECK-NEXT: 32
  end
endmodule
