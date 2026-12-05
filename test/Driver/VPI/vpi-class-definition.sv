// RUN: %target_clang %target_pic -c %S/Inputs/class-definition/probe.c -I%resource_dir/include -o %t.o
// RUN: talos --top=top -O1 --vpi=full --execution-tier=native %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

module child;
  virtual class Base #(parameter int N = 1);
  endclass
  class Derived extends Base #(2);
  endclass
  Derived d;
  import "DPI-C" context function void inspect_class_defs();
  initial begin
    d = new;
    inspect_class_defs();
  end
endmodule

module top;
  child left();
endmodule

// CHECK-DAG: Base virtual=1 same instance=1
// CHECK-DAG: Derived virtual=0 same instance=1
