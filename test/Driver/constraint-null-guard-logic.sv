// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: not --status=19 %t 2> %t.err | FileCheck %s
// RUN: FileCheck %s --check-prefix=SYMBOLS --implicit-check-not='error:' < %t.err

// IEEE 1800-2023 18.5.12: a subexpression that is false decides an &&, and one
// that is true an ||, although the other operand is an error, such as a read
// through a null handle or of an element that does not exist. That holds for
// four-state members as for two-state ones. A bitwise operator has no such rule.
// CHECK: skipped 1 1 1 1 1 1
// CHECK-NEXT: error 0 0
// CHECK-NEXT: unknown 0 1 1
// CHECK-NEXT: read 1 1 1 1
class Item;
  logic [3:0] state;
endclass
class Base;
  rand bit [3:0] a;
  Item h;
  bit enabled;
  int index = 9;
  logic [3:0] states[4] = '{5, 5, 5, 5};
endclass
class Implication extends Base;
  constraint c { h != null && h.state > 3 -> a == 1; }
endclass
class Condition extends Base;
  constraint c { if (h != null && h.state[1:0] == 3) a == 1; }
endclass
class Disjunction extends Base;
  constraint c { h == null || a == h.state; }
endclass
class Reversed extends Base;
  constraint c { a == h.state || h == null; }
endclass
class Element extends Base;
  constraint c { enabled && states[index] > 3 -> a == 1; }
endclass
class Nested extends Base;
  constraint c { !(h == null || (h.state != 7 && h.state < 9)) -> a == 1; }
endclass
class Bitwise extends Base;
  constraint c { ((h != null) & (h.state > 3)) -> a == 1; }
endclass
module top;
  Implication implication = new;
  Condition condition = new;
  Disjunction disjunction = new;
  Reversed reversed = new;
  Element element = new;
  Nested nested = new;
  Bitwise bitwise = new;
  initial begin
    Item item;
    $display("skipped %0d %0d %0d %0d %0d %0d", implication.randomize(),
             condition.randomize(), disjunction.randomize(),
             reversed.randomize(), element.randomize(), nested.randomize());
    element.enabled = 1;
    $display("error %0d %0d", bitwise.randomize(), element.randomize());
    item = new;
    implication.h = item;
    disjunction.h = item;
    $display("unknown %0d %0d %0d", implication.randomize(),
             nested.randomize(), condition.randomize());
    item.state = 7;
    condition.h = item;
    element.index = 2;
    $display("read %0d %0d %0d %0d", implication.randomize() && implication.a == 1,
             disjunction.randomize() && disjunction.a == 7,
             condition.randomize() && condition.a == 1,
             element.randomize() && element.a == 1);
  end
endmodule
// SYMBOLS: constraint-null-guard-logic.sv:24:18: error: constraint state contains X or Z
