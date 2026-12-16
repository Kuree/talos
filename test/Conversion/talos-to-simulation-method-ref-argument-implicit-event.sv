// RUN: not talos -emit-sim %s -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 9.4.2.2: @* waits for a change of what its statement reads.
// A ref formal of a method names its actual through an argument reference
// (13.5.2), which no implicit event list can watch: refuse it rather than
// never waking.

class K;
  int x;
  task f(ref logic s);
    // CHECK: :[[# @LINE + 1]]:5): error: an implicit event control cannot watch a ref argument of a method; name it in an event expression
    @* x = s;
  endtask
endclass

module top;
  logic a;
  initial begin
    automatic K k = new;
    k.f(a);
  end
endmodule
