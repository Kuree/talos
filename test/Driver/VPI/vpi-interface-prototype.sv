// RUN: %target_clang %target_pic -c %S/Inputs/vpi-interface-prototype.c -I%resource_dir/include -o %t.o
// RUN: talos --std=1800-2023 --top=top --vpi=read -O1 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s --match-full-lines

interface Bus;
  extern forkjoin task tick();
  modport provider(export tick);
endinterface

module agent(Bus.provider bus);
  task bus.tick();
    top.hits++;
  endtask
endmodule

module top;
  Bus a(), b();
  agent first(a), second(a), third(b);
  int hits;
  import "DPI-C" context function void inspect_implementation(string instance_name);
  initial begin
    inspect_implementation("top.a");
    inspect_implementation("top.b");
    a.tick();
    b.tick();
    $display("hits=%0d", hits);
  end
endmodule

// CHECK: top.a access=1 top.first.tick top.second.tick
// CHECK-NEXT: top.b access=1 top.third.tick
// CHECK-NEXT: hits=3
