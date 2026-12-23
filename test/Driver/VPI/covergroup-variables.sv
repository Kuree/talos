// A variable of a covergroup type is a vpiClassVar in every scope, and the
// implicit type_option of a covergroup or coverpoint is no variable of the
// scope around it (IEEE 1800-2023 19.3, 19.7, 37.17).

// RUN: %target_clang %target_pic -c %S/Inputs/covergroup-variables.c -I%resource_dir/include -o %t.o
// RUN: talos --vpi=full -O3 %s %t.o -o %t.exe
// RUN: %t.exe | FileCheck %s

package pack;
  bit shared;
  covergroup remote;
    coverpoint shared;
  endgroup
  remote handle = new;
endpackage

module top;
  bit value;
  covergroup group;
    type_option.weight = 3;
    coverpoint value { type_option.goal = 90; }
  endgroup
  group single = new;
  typedef group renamed;
  renamed several[2];
  renamed other;
  struct { group member; int number; } record;
  import "DPI-C" context function void walk();
  task automatic work(input group formal, input int number);
    group local_group;
    local_group = formal;
    local_group.sample();
    #1 walk();
  endtask
  initial begin
    group::type_option.weight = 4;
    work(single, 1);
    $display("%0d %0d %.2f", group::type_option.weight,
             group::value::type_option.goal, single.get_inst_coverage());
    $finish(0);
  end
endmodule

// CHECK: pack:: shared=vpiBitVar handle=vpiClassVar{{$}}
// CHECK-NEXT: top other=vpiClassVar record=vpiStructVar several=vpiRegArray single=vpiClassVar value=vpiBitVar{{$}}
// CHECK-NEXT: top.work formal=vpiClassVar number=vpiIntVar local_group=vpiClassVar{{$}}
// CHECK-NEXT: top.several[1] vpiClassVar
// CHECK-NEXT: top.record.member vpiClassVar
// CHECK-NEXT: 4 90 50.00
