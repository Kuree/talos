// RUN: rm -rf %t && mkdir -p %t
// RUN: talos --execution-tier=native -O3 %s -o %t/native
// RUN: %t/native | FileCheck %s

// An object that has nothing to randomize is still an object whose members a
// constraint reads, also if a class that extends its class has rand members
// (IEEE 1800-2023 18.4, 18.5.8, 18.5.12).
module top;
  class Config;
    int s = 5;
  endclass
  class Active extends Config;
    rand bit [3:0] v;
    constraint c { v == s + 1; }
  endclass
  class One;
    rand Config it;
    rand bit [3:0] t;
    constraint c { t == it.s; }
  endclass
  class Many;
    rand Config it[2];
    rand bit [4:0] t;
    constraint c {
      foreach (it[i]) if (it[i] != null) t > it[i].s;
      if (it[1] != null) t + it[1].s dist {[12:13] := 1};
    }
  endclass
  class Outer;
    rand Many many;
    constraint c { many.it[0].s == many.t - 3; }
  endclass
  One one = new;
  Many many = new;
  Outer outer = new;
  Active active = new;
  initial begin
    // CHECK: null 0
    $display("null %0d", one.randomize());
    one.it = new;
    // CHECK-NEXT: config 1 5
    $write("config %0d ", one.randomize());
    $display("%0d", one.t);
    one.it = active;
    // CHECK-NEXT: active 1 5 6
    $write("active %0d ", one.randomize());
    $display("%0d %0d", one.t, active.v);
    many.it[0] = active;
    // CHECK-NEXT: element null 1 1
    $write("element null %0d ", many.randomize());
    $display("%0d", many.t > 5);
    many.it[1] = new;
    // CHECK-NEXT: element config 1 1 6
    $write("element config %0d ", many.randomize());
    $display("%0d %0d", many.t + many.it[1].s inside {[12:13]}, active.v);
    many.it[0] = many.it[1];
    // CHECK-NEXT: elements config 1 1
    $write("elements config %0d ", many.randomize());
    $display("%0d", many.t + many.it[1].s inside {[12:13]});
    outer.many = many;
    // CHECK-NEXT: contained config 1 8
    $write("contained config %0d ", outer.randomize());
    $display("%0d", many.t);
    many.it[0] = null;
    // CHECK-NEXT: contained null 0
    $display("contained null %0d", outer.randomize());
  end
endmodule
