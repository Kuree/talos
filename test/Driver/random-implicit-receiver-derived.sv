// RUN: talos --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// The current object can have a derived dynamic type. Class-wide modes
// operate on that object (lrm-2023.txt:11705–11709,36301–36313,36405–36417).
module top;
  class Base;
    rand int base_value = 3;
    function void disable_random_variables();
      rand_mode(0);
    endfunction

    function void disable_constraints();
      constraint_mode(0);
    endfunction

    function string seeded_state();
      srandom(5);
      return get_randstate();
    endfunction
  endclass

  class Derived extends Base;
    rand int derived_value = 9;
    bit infeasible;
    constraint derived_rule {
      if (infeasible) {
        derived_value == 91;
        derived_value == 92;
      }
    }
  endclass

  Derived implicit_obj = new;
  Derived explicit_obj = new;
  Derived implicit_constraints = new;
  Derived explicit_constraints = new;
  initial begin
    int implicit_ok, explicit_ok;
    int implicit_on, explicit_on, implicit_off, explicit_off;
    string implicit_state;
    implicit_obj.disable_random_variables();
    explicit_obj.rand_mode(0);
    implicit_ok = implicit_obj.randomize();
    explicit_ok = explicit_obj.randomize();
    $display("implicit=%0d %0d %0d", implicit_ok, implicit_obj.base_value,
             implicit_obj.derived_value);
    $display("explicit=%0d %0d %0d", explicit_ok, explicit_obj.base_value,
             explicit_obj.derived_value);
    implicit_constraints.infeasible = 1;
    explicit_constraints.infeasible = 1;
    implicit_on = implicit_constraints.randomize();
    explicit_on = explicit_constraints.randomize();
    implicit_constraints.disable_constraints();
    explicit_constraints.constraint_mode(0);
    implicit_off = implicit_constraints.randomize();
    explicit_off = explicit_constraints.randomize();
    $display("implicit constraint on=%0d off=%0d", implicit_on, implicit_off);
    $display("explicit constraint on=%0d off=%0d", explicit_on, explicit_off);
    implicit_state = implicit_obj.seeded_state();
    explicit_obj.srandom(5);
    $display("seed state matches=%0b", implicit_state == explicit_obj.get_randstate());
    $finish;
  end
endmodule

// CHECK: implicit=1 3 9
// CHECK-NEXT: explicit=1 3 9
// CHECK-NEXT: implicit constraint on=0 off=1
// CHECK-NEXT: explicit constraint on=0 off=1
// CHECK-NEXT: seed state matches=1
