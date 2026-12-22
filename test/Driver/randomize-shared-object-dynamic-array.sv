// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// Two random handles may refer to one object. A set of objects is randomized, so
// its variables are solved
// once (IEEE 1800-2023 18.5.8 a), also when it has a dynamic array with
// constraints on its size and on its elements.

module top;
  class A;
    rand bit [7:0] k[];
    bit [7:0] low = 3;
    constraint elements {
      k.size() == 2;
      foreach (k[i]) k[i] == low + i;
    }
  endclass

  class S extends A;
    rand bit [7:0] m[];
    constraint above {
      m.size() == 2;
      foreach (m[i]) m[i] > k[i];
    }
  endclass

  class Pair;
    rand A a;
    rand S b;
  endclass

  Pair pair = new;
  A alone = new;
  S shared = new;
  bit passed;

  function bit holds(A object);
    if (object.k.size() != 2)
      return 0;
    foreach (object.k[i])
      if (object.k[i] != object.low + i)
        return 0;
    return 1;
  endfunction
  function bit holdsAbove(S object);
    if (object.m.size() != 2)
      return 0;
    foreach (object.m[i])
      if (object.m[i] <= object.k[i])
        return 0;
    return holds(object);
  endfunction

  initial begin
    pair.a = alone;
    pair.b = shared;
    shared.low = 7;
    passed = 1;
    repeat (20)
      passed &= pair.randomize() && holds(alone) && holdsAbove(shared);
    // CHECK: two objects: 1
    $display("two objects: %0d", passed);

    pair.a = shared;
    repeat (20)
      passed &= pair.randomize() && holdsAbove(shared);
    // CHECK-NEXT: one object: 1
    $display("one object: %0d", passed);
    $finish(0);
  end
endmodule
