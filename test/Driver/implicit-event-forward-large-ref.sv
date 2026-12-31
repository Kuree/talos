// RUN: talos %s -o %t
// RUN: %t | FileCheck %s

// 9.4.2.2, 13.5.2. Passing the tag by reference adds the entire
// variable, including a change to the last of its 65 queues.
typedef struct { int tag; int q[65][$]; } packet;
class Reader;
  function int peek(const ref int field);
    return field;
  endfunction
  task watch(ref packet x);
    forever @* $display("at %0d tag %0d", $time, peek(x.tag));
  endtask
endclass
module top;
  packet p;
  Reader r = new;
  initial #1 r.watch(p);
  initial begin
    p.q[64] = {1};
    #2 p.q[64][0] = 2;
    #1 p.tag = 5;
    #1 $finish;
  end
endmodule
// CHECK: at 2 tag 0
// CHECK-NEXT: at 3 tag 5
