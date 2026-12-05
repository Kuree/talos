// RUN: %target_clang %target_pic -c %S/Inputs/vpi-ordered-wait.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

module top;
  event first, last;
  for (genvar i = 0; i < 2; i++) begin : g
    event middle;
  end

  import "DPI-C" context function void inspect_wait();
  initial wait_order (last, g[1].middle, first, g[0].middle, last);
  initial begin
    inspect_wait();
    $finish;
  end
endmodule

// CHECK: event=top.last
// CHECK-NEXT: event=top.g[1].middle
// CHECK-NEXT: event=top.first
// CHECK-NEXT: event=top.g[0].middle
// CHECK-NEXT: event=top.last
// CHECK-NEXT: end
