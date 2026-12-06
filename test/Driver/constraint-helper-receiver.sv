// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// Side-effect-free helper functions can read their own receiver and return a
// state value to the solver. A random input still establishes priority
// (18.5.11, lrm-2023.txt:35533–35560).
module top;
  class Oracle;
    rand int limit = 6;

    virtual function int permitted();
      return limit;
    endfunction

    function bit accepts(int value);
      return value == limit;
    endfunction

    function int ceiling(int value);
      return value + limit;
    endfunction
  endclass

  class DerivedOracle extends Oracle;
    virtual function int permitted();
      return limit + 1;
    endfunction
  endclass

  class C;
    rand int value;
    Oracle oracle;
    constraint rules {
      if (oracle != null) {
        value == oracle.permitted();
      } else {
        value == 9;
      }
    }
    function new(Oracle helper);
      oracle = helper;
    endfunction
  endclass

  class D;
    rand int value;
    Oracle oracle = new;
    constraint rules { value == 6; oracle.accepts(value); }
  endclass

  class Unguarded;
    rand int value;
    Oracle oracle;
    constraint rules { value == oracle.permitted(); }
  endclass

  class RandomHelper;
    rand int value;
    rand Oracle oracle = new;
    constraint rules {
      value == oracle.permitted();
      oracle.limit == 25;
    }
  endclass

  class Priority;
    rand int x, y;
    Oracle oracle = new;
    constraint rules {
      y inside {2, 4, 8};
      x == 14;
      x <= oracle.ceiling(y);
    }
  endclass

  Oracle base = new;
  Oracle other = new;
  DerivedOracle derived = new;
  C first = new(base);
  C second = new(derived);
  C separate = new(other);
  C absent = new(null);
  D with_arg = new;
  Unguarded unguarded = new;
  RandomHelper random_helper = new;
  Priority priority_case = new;
  initial begin
    int scope_value;
    bit saw_failure, saw_success;
    derived.limit = 10;
    other.limit = 16;
    if (!first.randomize() || !second.randomize() || !absent.randomize() ||
        !separate.randomize() || !with_arg.randomize() ||
        !std::randomize(scope_value) with {scope_value == derived.permitted();})
      $fatal(1, "helper constraint failed");
    $display("base=%0d derived=%0d separate=%0d absent=%0d argument=%0d scope=%0d",
             first.value, second.value, separate.value, absent.value,
             with_arg.value, scope_value);
    base.limit = 20;
    if (!first.randomize() || !separate.randomize())
      $fatal(1, "updated helper constraint failed");
    $display("updated=%0d separate=%0d", first.value, separate.value);
    $display("unguarded null=%0d", unguarded.randomize());
    if (!random_helper.randomize())
      $fatal(1, "random helper constraint failed");
    $display("pre-solve limit=%0d randomized limit=%0d",
             random_helper.value, random_helper.oracle.limit);

    priority_case.srandom(13);
    repeat (32) begin
      if (priority_case.randomize()) begin
        if (priority_case.x != 14 || priority_case.y != 8)
          $fatal(1, "priority solve returned an invalid assignment");
        saw_success = 1;
      end else begin
        saw_failure = 1;
      end
    end
    // Solving y separately can choose 2 or 4, for which x=14 is infeasible.
    $display("priority failure=%0b success=%0b", saw_failure, saw_success);
    $finish;
  end
endmodule

// CHECK: base=6 derived=11 separate=16 absent=9 argument=6 scope=11
// CHECK-NEXT: updated=20 separate=16
// CHECK-NEXT: unguarded null=0
// CHECK-NEXT: pre-solve limit=6 randomized limit=25
// CHECK-NEXT: priority failure=1 success=1
