// vpiModule is the module that an object is in, also when a scope or an
// interface or program instance is in between, and vpiInstance is the immediate
// instance (IEEE 1800-2023 37.10 details 2 and 3, 37.5, 37.85).

// RUN: %target_clang %target_pic -c %S/Inputs/enclosing-instance.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

interface inner_bus;
  int deep;
endinterface

interface bus;
  int number;
  logic [3:0] vector;
  int elements[2];
  struct { int field; } record;
  event happened;
  inner_bus inner();
  if (1) begin : gen
    int generated;
  end
  task work(input int amount);
    int local_count;
  endtask
  function int count(int from);
    static int calls;
    return from;
  endfunction
  initial begin : block
    static int kept;
  end
endinterface

package pack;
  int shared;
endpackage

program prog;
  int tested;
endprogram

module child;
  bus b();
  task work(input int amount);
  endtask
  initial begin : block
    int kept;
    kept = 1;
  end
endmodule

module top;
  child c();
  prog p();
  import "DPI-C" context function void walk();
  initial begin
    #1 pack::shared = 1;
    walk();
    $finish(0);
  end
endmodule

// CHECK: top.c.b.number: top.c top.c.b
// CHECK-NEXT: top.c.b.vector: top.c top.c.b
// CHECK-NEXT: top.c.b.vector[1]: top.c top.c.b
// CHECK-NEXT: top.c.b.elements: top.c top.c.b
// CHECK-NEXT: top.c.b.elements[1]: top.c top.c.b
// CHECK-NEXT: top.c.b.record.field: top.c top.c.b
// CHECK-NEXT: top.c.b.happened: top.c top.c.b
// CHECK-NEXT: top.c.b.inner: top.c top.c.b
// CHECK-NEXT: top.c.b.inner.deep: top.c top.c.b.inner
// CHECK-NEXT: top.c.b.gen: top.c top.c.b
// CHECK-NEXT: top.c.b.gen.generated: top.c top.c.b
// CHECK-NEXT: top.c.b.work.amount: top.c top.c.b
// CHECK-NEXT: top.c.b.work.local_count: top.c top.c.b
// CHECK-NEXT: top.c.b.count.from: top.c top.c.b
// CHECK-NEXT: top.c.b.count.calls: top.c top.c.b
// CHECK-NEXT: top.c.b.block: top.c none
// CHECK-NEXT: top.c.b.block.kept: top.c top.c.b
// CHECK-NEXT: top.c.work.amount: top.c top.c
// CHECK-NEXT: top.c.block: top.c none
// CHECK-NEXT: top.c.block.kept: top.c top.c
// CHECK-NEXT: top.p: top top
// CHECK-NEXT: top.p.tested: top top.p
// CHECK-NEXT: pack::shared: none pack::
