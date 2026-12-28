// RUN: talos -O3 %s -o %t
// RUN: %t | FileCheck %s
// RUN: talos --execution-tier=bytecode %s -o %t.bytecode
// RUN: %t.bytecode | FileCheck %s

// IEEE 1800-2023 16.4: the action of a deferred assertion passes the values
// that its arguments have when the assertion is evaluated, wherever they are
// stored, and a ref argument is the variable when the action runs. A function
// in an argument is called at every evaluation, also when the report is
// flushed (16.4.2), but not for an action that is off (20.11).

module child;
  int x = 1;
endmodule

module top;
  class C;
    int field = 1;
    function void show(string kind, int value = field);
      $display("%s method %0d", kind, value);
    endfunction
  endclass

  child u();
  C c = new;
  int b = 1, calls;
  int q[$] = '{1, 2};
  bit t;

  function int get();
    return b;
  endfunction
  function int count();
    return ++calls;
  endfunction
  function automatic void both(const ref int live, input int value);
    $display("both %0d %0d", live, value);
  endfunction
  // The variables of the module are no arguments of this function.
  function automatic void check(int k);
    assert #0 (0) else $display("check %0d %0d", k, k + b);
  endfunction

  always @(t) flushed: assert #0 (0) else $display("count %0d", count());

  initial begin
    #1;
    assert #0 (0) else $display("observed %0d %0d %0d", get(), u.x, c.field);
    assert final (0) else $display("final %0d %0d %0d", get(), u.x, c.field);
    assume #0 (0) else both(b, get());
    cover #0 (1) c.show("cover");
    assert #0 (0) else $display("queue %p", q);
    check(3);
    b = 9; u.x = 9; c.field = 9; q.push_back(3);
    c = null;
    #1 t = 1;
    #0 t = 0;
    #1 $assertfailoff(0);
    assert #0 (0) else $display("off %0d", count());
    #1 $display("calls %0d", calls);
    $finish(0);
  end
endmodule

// CHECK: observed 1 1 1
// CHECK-NEXT: both 9 1
// CHECK-NEXT: cover method 1
// CHECK-NEXT: queue '{1, 2}
// CHECK-NEXT: check 3 4
// CHECK-NEXT: final 1 1 1
// CHECK-NEXT: count 2
// CHECK-NEXT: calls 2
