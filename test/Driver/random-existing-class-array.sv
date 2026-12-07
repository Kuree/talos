// RUN: talos -O3 --execution-tier=native %s -o %t
// RUN: %t --seed=7 | FileCheck %s

// A rand class-handle container keeps the existing handles and solves each
// object's fields (IEEE 1800-2023 18.4, 18.5.8, lrm-2023.txt:34411–34429,
// 35257–35261).
module top;
  class Item;
    rand int value;
  endclass
  class ConstrainedList;
    rand Item items[];
    constraint content { foreach (items[i]) items[i].value == 10 + i; }
  endclass
  class SameList;
    rand Item items[];
    constraint content { foreach (items[i]) items[i].value == 7; }
  endclass
  class FreeList;
    rand Item items[];
  endclass
  ConstrainedList constrained = new;
  SameList compatible = new;
  FreeList free = new;
  Item first = new;
  Item second = new;
  bit result;
  int one;
  initial begin
    constrained.items = '{first, second};
    result = constrained.randomize();
    $display("solved=%0b values=%0d,%0d retained=%0b", result, first.value,
             second.value, constrained.items[0] == first &&
                           constrained.items[1] == second);
    first.value = 76;
    constrained.items[1] = first;
    result = constrained.randomize();
    $display("conflict=%0b unchanged=%0d alias=%0b", result, first.value,
             constrained.items[0] == constrained.items[1]);

    compatible.items = '{first, first, second};
    result = compatible.randomize();
    $display("compatible=%0b values=%0d,%0d alias=%0b", result, first.value,
             second.value, compatible.items[0] == compatible.items[1]);

    first.value = 81;
    constrained.items[1] = null;
    result = constrained.randomize();
    $display("null-constraint=%0b unchanged=%0d null=%0b", result,
             first.value, constrained.items[1] == null);

    constrained.items[1] = second;
    first.value = 90;
    second.value = 52;
    first.value.rand_mode(0);
    result = constrained.randomize();
    $display("disabled=%0b values=%0d,%0d", result, first.value, second.value);
    first.value = 10;
    result = constrained.randomize();
    $display("disabled-valid=%0b values=%0d,%0d", result, first.value,
             second.value);
    first.value.rand_mode(1);

    free.items = '{first};
    free.srandom(17);
    if (!free.randomize()) $fatal(1, "single object solve failed");
    one = first.value;
    free.items = '{first, first, null};
    free.srandom(17);
    if (!free.randomize()) $fatal(1, "aliased object solve failed");
    $display("one-draw=%0b value=%0d same-object=%0b null=%0b",
             first.value == one, first.value,
             free.items[0] == first && free.items[1] == first,
             free.items[2] == null);
    $finish;
  end
endmodule

// CHECK: solved=1 values=10,11 retained=1
// CHECK-NEXT: conflict=0 unchanged=76 alias=1
// CHECK-NEXT: compatible=1 values=7,7 alias=1
// CHECK-NEXT: null-constraint=0 unchanged=81 null=1
// CHECK-NEXT: disabled=0 values=90,52
// CHECK-NEXT: disabled-valid=1 values=10,11
// CHECK-NEXT: one-draw=1 value=-1954900741 same-object=1 null=1
