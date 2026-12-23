// RUN: rm -rf %t && mkdir %t
// RUN: talos -O1 --execution-tier=bytecode %s -o %t/a
// RUN: not %t/a > %t/out 2> %t/err
// RUN: FileCheck %s < %t/out
// RUN: FileCheck %s --check-prefix=ERROR < %t/err

// IEEE 1800-2023 18.4, 18.5.8: every object in a random dynamic array is
// randomized, so h.n is a random variable when h names one of them.
// CHECK: outside 1
// CHECK-NEXT: null 1
// CHECK-NEXT: guarded 1
// CHECK-NEXT: disabled 1
// CHECK-NOT: {{.}}
// ERROR: FATAL: {{.*}}-error.sv:23: a constraint reads a random variable of an object in a random dynamic array, queue or associative array through another handle
class Item;
  rand bit [3:0] n;
endclass
class Items;
  rand Item items[];
  Item h;
  bit read = 1;
  rand bit [3:0] k;
  constraint c { if (read && h != null) k == h.n; }
endclass
module top;
  Items i;
  initial begin
    i = new;
    i.items = new[2];
    foreach (i.items[j]) i.items[j] = new;
    i.h = new;
    i.h.n = 7;
    $display("outside %0d", i.randomize() && i.k == 7);
    i.h = null;
    $display("null %0d", i.randomize());
    i.h = i.items[1];
    i.read = 0;
    $display("guarded %0d", i.randomize());
    i.read = 1;
    i.c.constraint_mode(0);
    $display("disabled %0d", i.randomize());
    i.c.constraint_mode(1);
    $display("inside %0d", i.randomize());
  end
endmodule
