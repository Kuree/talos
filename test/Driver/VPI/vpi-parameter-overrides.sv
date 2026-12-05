// RUN: timeout 600 %target_clang %target_pic -c %S/Inputs/vpi-parameter-overrides.c -I%resource_dir/include -o %t.o
// RUN: timeout 600 talos --top=top --vpi=read --execution-tier=native -O0 %s %t.o -o %t.exe
// RUN: timeout 300 %t.exe | FileCheck %s --match-full-lines

// CHECK: named value=9 default=7 real=4.5 real-default=2.5
// CHECK-NEXT: ordered value=11 default=7 real=2.5 real-default=2.5
// CHECK-NEXT: type effective=vpiByteTypespec default=vpiLogicTypespec
// CHECK-NEXT: named RHS=9 real RHS=4.5 ordered RHS=11

module leaf #(parameter P = 7,
              parameter real R = 2.5,
              parameter type T = logic);
  T payload;
endmodule

module top;
  leaf #(.P(9), .R(4.5), .T(byte)) named_i();
  leaf #(4'd11) ordered_i();

  import "DPI-C" context function void probe();
  initial begin
    probe();
    $finish;
  end
endmodule
