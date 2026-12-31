// RUN: talos -O0 %s -o %t.o0 && %t.o0 | FileCheck %s
// RUN: talos -O3 %s -o %t.o3 && %t.o3 | FileCheck %s
// RUN: talos -O3 --execution-tier=bytecode %s -o %t.bc && %t.bc | FileCheck %s

// IEEE 1800-2023 18.5.8, 18.8: a variable that rand_mode() disabled in an
// object that another object holds is a state variable there. It keeps its
// value, also one outside its enum type (18.3), and the constraints on the
// active variables hold with that value.

module top;
  typedef enum bit [2:0] {N1 = 1, N2 = 2} narrow_e;
  typedef enum logic [129:0] {W1 = 1, W2 = 2} wide_e;

  class Child;
    rand narrow_e e;
    rand wide_e w;
    rand narrow_e a[2];
    rand bit [3:0] v;
    constraint c { e == 5; w == 5; a[1] == 5; v == 3; }
  endclass
  class Table; rand bit [2:0] t; rand bit [1:0] v; constraint c { t < 2; v < 2; v[0] != t[0]; } endclass

  class Parent; rand Child child = new; endclass
  class CyclicParent; rand Child child = new; randc bit [2:0] z; constraint c { z == 6; } endclass
  class Grandparent; rand Parent parent = new; endclass
  class TableParent; rand Table child = new; endclass
  class HandleParent; rand Table child = new; rand bit [2:0] v; constraint c { v == child.t + 1; } endclass

  Parent parent = new; CyclicParent cyclic = new; Grandparent grandparent = new;
  TableParent table_parent = new; HandleParent handle_parent = new;
  int wrong, ok;

  function automatic void disable_in(Child child);
    child.e = narrow_e'(5); child.w = wide_e'(130'd5); child.a[1] = narrow_e'(5);
    child.e.rand_mode(0); child.w.rand_mode(0); child.a[1].rand_mode(0);
  endfunction

  function automatic void show(string name, int ok, Child child);
    $display("%s %0d %0d %0d %0d %0d %b", name, ok, child.e, child.w, child.a[1],
             child.v, child.a[0] inside {N1, N2});
  endfunction

  initial begin
    // CHECK: active 0
    $display("active %0d", parent.randomize());
    disable_in(parent.child); disable_in(cyclic.child); disable_in(grandparent.parent.child);
    // CHECK: nested 1 5 5 5 3 1
    ok = parent.randomize(); show("nested", ok, parent.child);
    // CHECK: direct 1 5 5 5 3 1
    ok = parent.child.randomize(); show("direct", ok, parent.child);
    // CHECK: cyclic 1 5 5 5 3 1
    ok = cyclic.randomize(); show("cyclic", ok, cyclic.child);
    // CHECK: z 6
    $display("z %0d", cyclic.z);
    // CHECK: deep 1 5 5 5 3 1
    ok = grandparent.randomize(); show("deep", ok, grandparent.parent.child);

    table_parent.child.t = 1; table_parent.child.t.rand_mode(0);
    repeat (8) wrong += !table_parent.randomize() || table_parent.child.t != 1 || table_parent.child.v != 0;
    handle_parent.child.t = 1; handle_parent.child.v = 0; handle_parent.child.rand_mode(0);
    repeat (8) wrong += !handle_parent.randomize() || handle_parent.child.t != 1 || handle_parent.v != 2;
    // CHECK: wrong 0
    $display("wrong %0d", wrong);
  end
endmodule
