// RUN: talos %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// A change to i wakes the fork. Writes to either object are silent.
class C;
  int q[$] = {0, 0};
endclass
module top;
  C h[2];
  int i;
  function automatic int other(int n);
    return 1 - n;
  endfunction
  function automatic void put(output int x);
    x = 5;
  endfunction
  initial #0 forever @* begin
    fork put(h[other(i)].q[0]); join
    $display("event %0d", $time);
  end
  initial begin
    h[0] = new;
    h[1] = new;
    #1 h[1].q[1] = 1;
    #1 h[0].q[1] = 2;
    #1 i = 1;
    #1 h[1].q[1] = 3;
    #1 h[0].q[1] = 4;
    #1 $display("done");
    $finish;
  end
endmodule
// CHECK-NOT: {{.}}
// CHECK: event 3
// CHECK-NEXT: done
