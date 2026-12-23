// A static named event of a class method that has its own storage, since it is
// assigned, belongs to the method that the class declares (IEEE 1800-2023
// 37.27, 37.41).

// RUN: %target_clang %target_pic -c %S/Inputs/class-method-static-event.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

module top;
  class holder;
    function void trigger();
      static event first = null;
      static event second;
      first = second;
      ->first;
    endfunction
    static task wait_none();
      static event third = null;
      ->third;
    endtask
  endclass
  function void plain();
    static event fourth = null;
    ->fourth;
  endfunction
  holder object = new;
  import "DPI-C" context function void walk();
  initial begin
    object.trigger();
    holder::wait_none();
    plain();
    walk();
    $finish(0);
  end
endmodule

// CHECK: top.holder::trigger.first scope top.holder::trigger module top
// CHECK-NEXT: top.holder::trigger.second scope top.holder::trigger module top
// CHECK-NEXT: top.holder::wait_none.third scope top.holder::wait_none module top
// CHECK-NEXT: top.plain.fourth scope top.plain module top
