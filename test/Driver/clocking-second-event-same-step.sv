// RUN: talos -O0 --vpi=off %s -o %t && %t | FileCheck %s
// RUN: talos -O3 --vpi=off %s -o %t && %t | FileCheck %s

// A process that resumes at the event of a clocking block changes the clock of
// the block again. The next Observed region of the time step has the event of
// that change, for which `@(cb)` and each cycle of `##2` wait (IEEE 1800-2023
// 4.5, 14.10, 14.11).
// CHECK: again 5 0
// CHECK-NEXT: twice 5 0
// CHECK-NEXT: loop 5 5 15

module top;
  bit q, r, s;
  int again, twice, loop[$];
  bit at_again, at_twice;
  clocking cq @(q); endclocking
  default clocking cr @(r); endclocking
  clocking cs @(s); endclocking

  initial begin
    #5 q <= 1; r <= 1; s <= 1;
    #10 q <= 1; r <= 1; s <= 1;
    #10 $display("again %0d %b\ntwice %0d %b\nloop %0d %0d %0d", again,
                 at_again, twice, at_twice, loop[0], loop[1], loop[2]);
  end
  initial begin
    @(cq);
    q = 0;
    @(cq);
    again = $time;
    at_again = q;
  end
  initial begin
    @(cr);
    r = 0;
  end
  initial begin
    ##2;
    twice = $time;
    at_twice = r;
  end
  initial
    forever begin
      @(cs) loop.push_back($time);
      if (loop.size() == 1) s = 0;
    end
endmodule
