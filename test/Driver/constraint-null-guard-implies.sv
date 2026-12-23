// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t | FileCheck %s

// p -> q is !p || q (IEEE 1800-2023 11.4.7), so a p that is false or a q that is
// true decides it although the other operand is an error, such as a read through
// a null handle (18.5.12). An equivalence needs both operands.
// CHECK: skipped 1 1 1 1 1 1
// CHECK-NEXT: values 1 1 1 1 1
// CHECK-NEXT: error 0 0 0
// CHECK-NEXT: read 1 1 1
class Item;
  bit [7:0] count = 5;
  logic [3:0] state = 4;
endclass
class Base;
  rand bit [1:0] a, b;
  Item h;
  bit enabled, always_on = 1;
endclass
class Nested extends Base;
  constraint c { ((h != null) -> (h.count > 3)) -> a == 1; }
endclass
class FourState extends Base;
  constraint c { ((h != null) -> (h.state > 3)) -> a == 1; }
endclass
class Consequent extends Base;
  constraint c { ((h.count > 3) -> always_on) -> a == 1; }
endclass
class Condition extends Base;
  constraint c { if ((h != null) -> h.state[0]) a == 1; else a == 2; }
endclass
class Mixed extends Base;
  constraint c { ((h != null) -> (h.count > b)) -> a == 1; }
endclass
class Negated extends Base;
  constraint c { !((h != null) -> (h.count > 3)) -> a == 1; }
endclass
class Enabled extends Base;
  constraint c { ((enabled || h != null) -> (h.count > 3)) -> a == 1; }
endclass
class Unknown extends Base;
  constraint c { ((h.state > 3) -> enabled) -> a == 1; }
endclass
class Equivalence extends Base;
  constraint c { ((h != null) <-> (h.count > 3)) -> a == 1; }
endclass
module top;
  Nested nested = new;
  FourState four_state = new;
  Consequent consequent = new;
  Condition condition = new;
  Mixed mixed = new;
  Negated negated = new;
  Enabled enabled = new;
  Unknown unknown = new;
  Equivalence equivalence = new;
  initial begin
    Item item;
    $display("skipped %0d %0d %0d %0d %0d %0d", nested.randomize(),
             four_state.randomize(), consequent.randomize(),
             condition.randomize(), mixed.randomize(), negated.randomize());
    $display("values %0d %0d %0d %0d %0d", nested.a, four_state.a,
             consequent.a, condition.a, mixed.a);
    enabled.enabled = 1;
    $display("error %0d %0d %0d", enabled.randomize(), unknown.randomize(),
             equivalence.randomize());
    item = new;
    nested.h = item;
    unknown.h = item;
    equivalence.h = item;
    $display("read %0d %0d %0d", nested.randomize() && nested.a == 1,
             unknown.randomize(),
             equivalence.randomize() && equivalence.a == 1);
  end
endmodule
