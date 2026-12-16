// RUN: talos -O0 %s -o %t
// RUN: %t | FileCheck %s

// IEEE 1800-2023 13.5.1: an inout formal copies its actual in at the call,
// converted to the formal's type if they differ, so a wait that calls the
// function reads the actual and wakes when it changes (9.4.3).

function automatic int get(inout int x);
  return x;
endfunction

function automatic int inc(inout int x);
  x++;
  return x;
endfunction

class K;
  task t(ref int r);
    wait (get(r) == 5) $display("%0t method r=%0d", $time, r);
  endtask
endclass

module top;
  int y, w, v;
  int unsigned u;
  bit [31:0] b;
  K k = new;
  initial begin
    fork
      begin wait (get(y) == 5) $display("%0t wait y=%0d", $time, y); end
      begin wait (get(u) == 5) $display("%0t unsigned u=%0d", $time, u); end
      begin wait (get(b) == 5) $display("%0t bits b=%0d", $time, b); end
      k.t(w);
      begin wait (inc(v) == 3) $display("%0t inc v=%0d", $time, v); end
    join_none
    #1 y = 5; u = 5; b = 5; w = 5; v = 0;
    #1 v = 2;
    #1 $display("%0t end v=%0d", $time, v);
    $finish;
  end
endmodule

// The wait evaluates inc(v) when it starts and when v changes, each time once.
// CHECK-NOT: {{^1 inc}}
// CHECK-DAG: 1 wait y=5
// CHECK-DAG: 1 unsigned u=5
// CHECK-DAG: 1 bits b=5
// CHECK-DAG: 1 method r=5
// CHECK-DAG: 2 inc v=3
// CHECK: 3 end v=3
