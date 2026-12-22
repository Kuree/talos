// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s
// RUN: %t/native +stop | FileCheck %s --check-prefix=STOP
// RUN: talos -emit-sim -O0 %s -o %t/sim.mlir
// RUN: FileCheck %s --check-prefix=SIM --input-file=%t/sim.mlir

// The plan for each combination of the classes of the elements of an array of
// rand handles has a function of its own, which reads the variables and the
// object of the caller, and whose hooks may end the simulation
// (IEEE 1800-2023 18.5.8, 18.6.2, 18.7).
module top;
  int hooks;
  class Item;
    rand bit [3:0] v;
    constraint k { v > 2; }
    function void post_randomize();
      ++hooks;
      if (v == 15) $finish;
    endfunction
  endclass
  class Low extends Item;
    constraint s { v < 9; }
  endclass
  class Holder;
    rand Item m[3];
    int id = 7;
  endclass
  class User;
    Holder h = new;
    int id = 3;
    function automatic int pick(int first, ref int last);
      int sum = first + last;
      return h.randomize() with {
        m[0].v == local::first; m[2].v == last; m[1].v == sum - local::id;
      };
    endfunction
  endclass
  User user = new;
  Low low = new;
  int last = 6, ok, seen;
  // SIM: simulation.func private @unit_1(
  // SIM-NOT: simulation.random.solve
  // SIM: simulation.call @unit_1.$randomize.0(
  // SIM-NOT: simulation.random.solve
  // SIM: simulation.func 
  initial begin
    foreach (user.h.m[i]) user.h.m[i] = new;
    user.h.m[1] = low;
    // CHECK: caller 1 4 7 6 3
    $write("caller %0d ", user.pick(4, last));
    $display("%0d %0d %0d %0d", user.h.m[0].v, low.v, user.h.m[2].v, hooks);
    last = 9;
    // CHECK-NEXT: caller 0 4 7 6 3
    $write("caller %0d ", user.pick(4, last));
    $display("%0d %0d %0d %0d", user.h.m[0].v, low.v, user.h.m[2].v, hooks);
    for (int i = 3; i < 9; ++i) begin
      ok = user.h.randomize() with { m[1].v == i; m[0].v == m[2].v; };
      seen += ok && low.v == i && user.h.m[0].v == user.h.m[2].v;
    end
    // CHECK-NEXT: loop 6
    $display("loop %0d", seen);
    if ($test$plusargs("stop")) begin
      $display("last");
      void'(user.h.randomize() with { m[0].v == 15; });
      $display("reached");
      $fatal;
    end
  end
  // STOP: last
  // STOP-NOT: reached
endmodule
